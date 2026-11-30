/**
 * @file builtin_store.c
 * @brief Hash-based builtin command registry implementation.
 *
 * Uses open addressing with linear probing and FNV-1a hashing.
 * The table grows by doubling when the load factor (live + tombstones)
 * exceeds 70%.  On growth, tombstones are purged.
 */

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include "builtin_store.h"
#include "miga/frame.h"

#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <stdio.h>

#include "miga/xalloc.h"

/* ============================================================================
 * Constants
 * ============================================================================ */

/** Initial number of hash-table slots.  Must be a power of two. */
#define BUILTIN_STORE_INITIAL_CAPACITY 32

/** Load-factor threshold (percent).  Grow when (count + tombstones) * 100 / capacity > this. */
#define BUILTIN_STORE_LOAD_FACTOR_PCT 70

/* ============================================================================
 * FNV-1a Hash
 * ============================================================================ */

/**
 * Compute the FNV-1a hash of a NUL-terminated string.
 *
 * FNV-1a is fast, has good avalanche properties, and produces very few
 * collisions on short identifier-like strings — ideal for command names.
 */
static uint32_t fnv1a_hash(const char *str)
{
    uint32_t hash = 2166136261u; /* FNV offset basis */
    for (const unsigned char *p = (const unsigned char *)str; *p; p++)
    {
        hash ^= *p;
        hash *= 16777619u; /* FNV prime */
    }
    return hash;
}

/* ============================================================================
 * Internal Helpers
 * ============================================================================ */

/**
 * Find the slot for @p name, or the first empty/tombstone slot where it
 * would be inserted.
 *
 * @param entries   The hash table array.
 * @param capacity  Number of slots (must be a power of two).
 * @param name      The name to look up.
 * @param hash      Precomputed FNV-1a hash of @p name.
 * @return          Index into @p entries.
 */
static size_t find_slot(const builtin_entry_t *entries, size_t capacity, const char *name,
                        uint32_t hash)
{
    size_t mask = capacity - 1; /* capacity is always a power of two */
    size_t idx = hash & mask;
    size_t first_tombstone = SIZE_MAX;

    for (size_t i = 0; i < capacity; i++)
    {
        size_t probe = (idx + i) & mask;
        const builtin_entry_t *e = &entries[probe];

        switch (e->state)
        {
        case BUILTIN_SLOT_EMPTY:
            /* Name is not in the table.  Return the first tombstone we
               passed if there was one, otherwise this empty slot. */
            return (first_tombstone != SIZE_MAX) ? first_tombstone : probe;

        case BUILTIN_SLOT_TOMBSTONE:
            if (first_tombstone == SIZE_MAX)
                first_tombstone = probe;
            break;

        case BUILTIN_SLOT_OCCUPIED:
            if (e->hash == hash && strcmp(e->name, name) == 0)
                return probe; /* Found it. */
            break;
        }
    }

    /* Table is full (should never happen if load factor is maintained). */
    return (first_tombstone != SIZE_MAX) ? first_tombstone : 0;
}

/**
 * Grow the table to @p new_capacity and rehash all live entries.
 * Tombstones are purged during rehash.
 */
static bool grow(builtin_store_t *store, size_t new_capacity)
{
    builtin_entry_t *new_entries = xcalloc(new_capacity, sizeof(builtin_entry_t));
    if (!new_entries)
        return false;

    /* All slots in new_entries start as BUILTIN_SLOT_EMPTY (zero-init). */

    /* Reinsert every live entry. */
    for (size_t i = 0; i < store->capacity; i++)
    {
        builtin_entry_t *old = &store->entries[i];
        if (old->state != BUILTIN_SLOT_OCCUPIED)
        {
            /* Free tombstoned names (shouldn't have any, but be safe). */
            if (old->name)
            {
                xfree(old->name);
                old->name = NULL;
            }
            continue;
        }

        size_t slot = find_slot(new_entries, new_capacity, old->name, old->hash);
        new_entries[slot] = *old; /* Shallow copy — we take ownership of old->name. */
    }

    xfree(store->entries);
    store->entries = new_entries;
    store->capacity = new_capacity;
    store->tombstones = 0; /* All purged during rehash. */

    return true;
}

/**
 * Ensure there is room for at least one more entry, growing if needed.
 */
static bool ensure_capacity(builtin_store_t *store)
{
    size_t used = store->count + store->tombstones;
    if (used * 100 / store->capacity > BUILTIN_STORE_LOAD_FACTOR_PCT)
        return grow(store, store->capacity * 2);
    return true;
}

/* ============================================================================
 * Lifecycle
 * ============================================================================ */

/* Release what an entry owns: its user data (through its free callback), its
 * strings and its name. Leaves the slot empty of contents. */
static void entry_release(builtin_entry_t *e)
{
    if (e->free_user_data)
        e->free_user_data(e->user_data);
    xfree(e->provider);
    xfree(e->synopsis);
    xfree(e->name);
    e->name = NULL;
    e->fn = NULL;
    e->ex_fn = NULL;
    e->user_data = NULL;
    e->free_user_data = NULL;
    e->provider = NULL;
    e->synopsis = NULL;
    e->is_host = false;
    e->disabled = false;
}

builtin_store_t *builtin_store_create(void)
{
    builtin_store_t *store = xcalloc(1, sizeof(builtin_store_t));
    if (!store)
        return NULL;

    store->entries = xcalloc(BUILTIN_STORE_INITIAL_CAPACITY, sizeof(builtin_entry_t));
    if (!store->entries)
    {
        xfree(store);
        return NULL;
    }

    store->capacity = BUILTIN_STORE_INITIAL_CAPACITY;
    store->count = 0;
    store->tombstones = 0;

    return store;
}

void builtin_store_destroy(builtin_store_t **store_ptr)
{
    if (!store_ptr || !*store_ptr)
        return;

    builtin_store_t *store = *store_ptr;

    for (size_t i = 0; i < store->capacity; i++)
    {
        if (store->entries[i].state == BUILTIN_SLOT_OCCUPIED)
            entry_release(&store->entries[i]);
    }

    xfree(store->entries);
    xfree(store);
    *store_ptr = NULL;
}

/* ============================================================================
 * Mutation
 * ============================================================================ */

bool builtin_store_define(builtin_store_t *store, const char *name, const builtin_impl_t *impl)
{
    if (!store || !name || !impl || (!impl->fn && !impl->ex_fn))
        return false;

    if (!ensure_capacity(store))
        return false;

    uint32_t hash = fnv1a_hash(name);
    size_t slot = find_slot(store->entries, store->capacity, name, hash);
    builtin_entry_t *e = &store->entries[slot];

    if (e->state == BUILTIN_SLOT_OCCUPIED)
    {
        /* Replace: release the old definition, keeping the name allocation
         * (and not freeing user data that the new definition reuses). */
        char *keep_name = e->name;
        e->name = NULL;
        if (e->user_data == impl->user_data)
            e->free_user_data = NULL;
        entry_release(e);
        e->name = keep_name;
    }
    else
    {
        /* New entry.  If we're reusing a tombstone, adjust the count. */
        e->name = xstrdup(name);
        if (!e->name)
            return false;
        if (e->state == BUILTIN_SLOT_TOMBSTONE)
            store->tombstones--;
        e->state = BUILTIN_SLOT_OCCUPIED;
        e->hash = hash;
        store->count++;
    }

    e->fn = impl->fn;
    e->ex_fn = impl->ex_fn;
    e->user_data = impl->user_data;
    e->free_user_data = impl->free_user_data;
    e->provider = impl->provider ? xstrdup(impl->provider) : NULL;
    e->synopsis = impl->synopsis ? xstrdup(impl->synopsis) : NULL;
    e->category = impl->category;
    e->is_host = impl->is_host;
    e->disabled = false;
    return true;
}

bool builtin_store_set(builtin_store_t *store, const char *name, miga_builtin_fn_t fn,
                       miga_builtin_category_t category)
{
    builtin_impl_t impl = {.fn = fn, .category = category};
    return builtin_store_define(store, name, &impl);
}

bool builtin_store_remove(builtin_store_t *store, const char *name)
{
    if (!store || !name)
        return false;

    uint32_t hash = fnv1a_hash(name);
    size_t slot = find_slot(store->entries, store->capacity, name, hash);
    builtin_entry_t *e = &store->entries[slot];

    if (e->state != BUILTIN_SLOT_OCCUPIED)
        return false;

    entry_release(e);
    e->state = BUILTIN_SLOT_TOMBSTONE;

    store->count--;
    store->tombstones++;

    return true;
}

void builtin_store_clear(builtin_store_t *store)
{
    if (!store)
        return;

    for (size_t i = 0; i < store->capacity; i++)
    {
        if (store->entries[i].state == BUILTIN_SLOT_OCCUPIED)
            entry_release(&store->entries[i]);
        store->entries[i].state = BUILTIN_SLOT_EMPTY;
    }

    store->count = 0;
    store->tombstones = 0;
}

/* ============================================================================
 * Lookup
 * ============================================================================ */

bool builtin_store_has(const builtin_store_t *store, const char *name)
{
    if (!store || !name)
        return false;

    uint32_t hash = fnv1a_hash(name);
    size_t slot = find_slot(store->entries, store->capacity, name, hash);

    return store->entries[slot].state == BUILTIN_SLOT_OCCUPIED && !store->entries[slot].disabled;
}

/* Stands in for a function while a disabled marker is being made; never run. */
static int disabled_placeholder(miga_frame_t *frame, strlist_t *args)
{
    (void)frame;
    (void)args;
    return EXEC_EXIT_NOT_FOUND;
}

bool builtin_store_disable(builtin_store_t *store, const char *name)
{
    if (!store || !name)
        return false;
    /* define a placeholder, then turn it into a marker */
    builtin_impl_t impl = {.fn = disabled_placeholder, .category = MIGA_BUILTIN_CATEGORY_REGULAR};
    if (!builtin_store_define(store, name, &impl))
        return false;
    uint32_t hash = fnv1a_hash(name);
    builtin_entry_t *e = &store->entries[find_slot(store->entries, store->capacity, name, hash)];
    e->fn = NULL;
    e->disabled = true;
    return true;
}

void builtin_store_for_each_entry(const builtin_store_t *store, builtin_store_entry_fn_t callback,
                                  void *context)
{
    if (!store || !callback)
        return;
    for (size_t i = 0; i < store->capacity; i++)
        if (store->entries[i].state == BUILTIN_SLOT_OCCUPIED)
            callback(&store->entries[i], context);
}

bool builtin_store_has_entry(const builtin_store_t *store, const char *name)
{
    if (!store || !name)
        return false;
    uint32_t hash = fnv1a_hash(name);
    return store->entries[find_slot(store->entries, store->capacity, name, hash)].state ==
           BUILTIN_SLOT_OCCUPIED;
}

const builtin_entry_t *builtin_store_find(const builtin_store_t *store, const char *name)
{
    if (!store || !name)
        return NULL;

    uint32_t hash = fnv1a_hash(name);
    size_t slot = find_slot(store->entries, store->capacity, name, hash);
    const builtin_entry_t *e = &store->entries[slot];
    return (e->state == BUILTIN_SLOT_OCCUPIED && !e->disabled) ? e : NULL;
}

miga_builtin_fn_t builtin_store_get(const builtin_store_t *store, const char *name)
{
    if (!store || !name)
        return NULL;

    uint32_t hash = fnv1a_hash(name);
    size_t slot = find_slot(store->entries, store->capacity, name, hash);
    const builtin_entry_t *e = &store->entries[slot];

    if (e->state == BUILTIN_SLOT_OCCUPIED && !e->disabled)
        return e->fn;

    return NULL;
}

bool builtin_store_lookup(const builtin_store_t *store, const char *name, miga_builtin_fn_t *fn_out,
                          miga_builtin_category_t *category_out)
{
    if (!store || !name)
        return false;

    uint32_t hash = fnv1a_hash(name);
    size_t slot = find_slot(store->entries, store->capacity, name, hash);
    const builtin_entry_t *e = &store->entries[slot];

    if (e->state != BUILTIN_SLOT_OCCUPIED || e->disabled)
        return false;

    if (fn_out)
        *fn_out = e->fn;
    if (category_out)
        *category_out = e->category;

    return true;
}

/* ============================================================================
 * Queries
 * ============================================================================ */

size_t builtin_store_count(const builtin_store_t *store)
{
    if (!store)
        return 0;
    return store->count;
}

/* ============================================================================
 * Iteration
 * ============================================================================ */

void builtin_store_for_each(const builtin_store_t *store, builtin_store_iter_fn_t callback,
                            void *context)
{
    if (!store || !callback)
        return;

    for (size_t i = 0; i < store->capacity; i++)
    {
        const builtin_entry_t *e = &store->entries[i];
        if (e->state == BUILTIN_SLOT_OCCUPIED && !e->disabled)
            callback(e->name, e->fn, e->category, context);
    }
}

/* ============================================================================
 * Stream Accessors
 * ============================================================================ */

#include <stdio.h>

/* The streams a builtin reads and writes: see frame_stdin() in frame.h. */
FILE *builtin_stdin(miga_frame_t *frame)
{
    return frame_stdin(frame);
}

FILE *builtin_stdout(miga_frame_t *frame)
{
    return frame_stdout(frame);
}

FILE *builtin_stderr(miga_frame_t *frame)
{
    return frame_stderr(frame);
}

int builtin_run(miga_frame_t *frame, const builtin_entry_t *entry, const char *name, strlist_t *args)
{
    /* Copied first: the builtin may change the store (and move the entry) */
    miga_builtin_fn_t fn = entry->fn;
    miga_builtin_ex_fn_t ex_fn = entry->ex_fn;
    void *user_data = entry->user_data;
    int status = ex_fn ? ex_fn(frame, args, user_data) : fn(frame, args);

    FILE *out = builtin_stdout(frame);
    errno = 0;
    if (fflush(out) != 0 || ferror(out))
    {
        fprintf(builtin_stderr(frame), "%s: write error: %s\n", name, strerror(errno ? errno : EIO));
        clearerr(out);
        if (status == 0)
            status = 1;
    }
    return status;
}

/* ============================================================================
 * Default Builtin Registration
 * ============================================================================ */

#include "builtins.h"

/* The migash builtins. Installed into an executor's store at setup, except
 * where the host has already defined a builtin of the same name; also the
 * reference for which names are POSIX special builtins, which a host can
 * never replace or remove. */
static const builtin_default_t builtin_defaults[] = {
    /* -- POSIX special builtins ------------------------------------------- */
    {"break", (miga_builtin_fn_t)builtin_break, MIGA_BUILTIN_CATEGORY_SPECIAL},
    {":", (miga_builtin_fn_t)builtin_colon, MIGA_BUILTIN_CATEGORY_SPECIAL},
    {"continue", (miga_builtin_fn_t)builtin_continue, MIGA_BUILTIN_CATEGORY_SPECIAL},
    {".", (miga_builtin_fn_t)builtin_dot, MIGA_BUILTIN_CATEGORY_SPECIAL},
    {"eval", (miga_builtin_fn_t)builtin_eval, MIGA_BUILTIN_CATEGORY_SPECIAL},
    {"exec", (miga_builtin_fn_t)builtin_exec, MIGA_BUILTIN_CATEGORY_SPECIAL},
    {"exit", (miga_builtin_fn_t)builtin_exit, MIGA_BUILTIN_CATEGORY_SPECIAL},
    {"export", (miga_builtin_fn_t)builtin_export, MIGA_BUILTIN_CATEGORY_SPECIAL},
    {"readonly", (miga_builtin_fn_t)builtin_readonly, MIGA_BUILTIN_CATEGORY_SPECIAL},
    {"return", (miga_builtin_fn_t)builtin_return, MIGA_BUILTIN_CATEGORY_SPECIAL},
    {"set", (miga_builtin_fn_t)builtin_set, MIGA_BUILTIN_CATEGORY_SPECIAL},
    {"shift", (miga_builtin_fn_t)builtin_shift, MIGA_BUILTIN_CATEGORY_SPECIAL},
    {"times", (miga_builtin_fn_t)builtin_times, MIGA_BUILTIN_CATEGORY_SPECIAL},
    {"trap", (miga_builtin_fn_t)builtin_trap, MIGA_BUILTIN_CATEGORY_SPECIAL},
    {"unset", (miga_builtin_fn_t)builtin_unset, MIGA_BUILTIN_CATEGORY_SPECIAL},
    /* -- Regular builtins ------------------------------------------------- */
    {"cd", (miga_builtin_fn_t)builtin_cd, MIGA_BUILTIN_CATEGORY_REGULAR},
    {"pwd", (miga_builtin_fn_t)builtin_pwd, MIGA_BUILTIN_CATEGORY_REGULAR},
#ifdef MIGA_UCRT_API
    /* Windows has no ls(1); provide a minimal one */
    {"ls", (miga_builtin_fn_t)builtin_ls, MIGA_BUILTIN_CATEGORY_REGULAR},
#endif
    {"echo", (miga_builtin_fn_t)builtin_echo, MIGA_BUILTIN_CATEGORY_REGULAR},
    {"printf", (miga_builtin_fn_t)builtin_printf, MIGA_BUILTIN_CATEGORY_REGULAR},
    {"[", (miga_builtin_fn_t)builtin_bracket, MIGA_BUILTIN_CATEGORY_REGULAR},
    {"test", (miga_builtin_fn_t)builtin_test, MIGA_BUILTIN_CATEGORY_REGULAR},
    {"alias", (miga_builtin_fn_t)builtin_alias, MIGA_BUILTIN_CATEGORY_REGULAR},
    {"unalias", (miga_builtin_fn_t)builtin_unalias, MIGA_BUILTIN_CATEGORY_REGULAR},
    {"getopts", (miga_builtin_fn_t)builtin_getopts, MIGA_BUILTIN_CATEGORY_REGULAR},
    {"jobs", (miga_builtin_fn_t)builtin_jobs, MIGA_BUILTIN_CATEGORY_REGULAR},
    {"kill", (miga_builtin_fn_t)builtin_kill, MIGA_BUILTIN_CATEGORY_REGULAR},
    {"wait", (miga_builtin_fn_t)builtin_wait, MIGA_BUILTIN_CATEGORY_REGULAR},
    {"read", (miga_builtin_fn_t)builtin_read, MIGA_BUILTIN_CATEGORY_REGULAR},
    {"command", (miga_builtin_fn_t)builtin_command, MIGA_BUILTIN_CATEGORY_REGULAR},
    {"type", (miga_builtin_fn_t)builtin_type, MIGA_BUILTIN_CATEGORY_REGULAR},
    {"hash", (miga_builtin_fn_t)builtin_hash, MIGA_BUILTIN_CATEGORY_REGULAR},
#ifdef MIGA_POSIX_API
    {"ulimit", (miga_builtin_fn_t)builtin_ulimit, MIGA_BUILTIN_CATEGORY_REGULAR},
#endif
#ifdef MIGA_POSIX_API
    {"umask", (miga_builtin_fn_t)builtin_umask, MIGA_BUILTIN_CATEGORY_REGULAR},
#endif
    {"fg", (miga_builtin_fn_t)builtin_fg, MIGA_BUILTIN_CATEGORY_REGULAR},
    {"bg", (miga_builtin_fn_t)builtin_bg, MIGA_BUILTIN_CATEGORY_REGULAR},
    {"basename", (miga_builtin_fn_t)builtin_basename, MIGA_BUILTIN_CATEGORY_REGULAR},
    {"dirname", (miga_builtin_fn_t)builtin_dirname, MIGA_BUILTIN_CATEGORY_REGULAR},
    {"true", (miga_builtin_fn_t)builtin_true, MIGA_BUILTIN_CATEGORY_REGULAR},
    {"false", (miga_builtin_fn_t)builtin_false, MIGA_BUILTIN_CATEGORY_REGULAR},
    /* -- miga extensions -------------------------------------------------- */
    {"miga_dirnamevar", (miga_builtin_fn_t)builtin_miga_dirnamevar, MIGA_BUILTIN_CATEGORY_REGULAR},
    {"miga_printfvar", (miga_builtin_fn_t)builtin_miga_printfvar, MIGA_BUILTIN_CATEGORY_REGULAR},
    {"miga_cat", (miga_builtin_fn_t)builtin_miga_cat, MIGA_BUILTIN_CATEGORY_REGULAR},
};

const builtin_default_t *builtin_default_table(size_t *count)
{
    *count = sizeof builtin_defaults / sizeof builtin_defaults[0];
    return builtin_defaults;
}

const builtin_default_t *builtin_default_find(const char *name)
{
    if (!name)
        return NULL;
    for (size_t i = 0; i < sizeof builtin_defaults / sizeof builtin_defaults[0]; i++)
        if (strcmp(builtin_defaults[i].name, name) == 0)
            return &builtin_defaults[i];
    return NULL;
}

bool builtin_is_special_name(const char *name)
{
    const builtin_default_t *d = builtin_default_find(name);
    return d && d->category == MIGA_BUILTIN_CATEGORY_SPECIAL;
}

bool builtins_init_default(builtin_store_t *store, bool specials_only)
{
    if (!store)
        return false;

    bool ok = true;
    for (size_t i = 0; i < sizeof builtin_defaults / sizeof builtin_defaults[0]; i++)
    {
        const builtin_default_t *d = &builtin_defaults[i];
        /* a builtin the host defined or disabled before setup stays so */
        if (builtin_store_has_entry(store, d->name))
            continue;
        if (specials_only && d->category != MIGA_BUILTIN_CATEGORY_SPECIAL)
            continue;
        ok = builtin_store_set(store, d->name, d->fn, d->category) && ok;
    }
    return ok;
}
