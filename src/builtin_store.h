#ifndef BUILTIN_STORE_H
#define BUILTIN_STORE_H

/**
 * @file builtin_store.h
 * @brief Hash-based registry mapping builtin command names to their
 *        implementations and metadata.
 *
 * This is an internal data structure used by the executor.  Library
 * consumers register builtins through the public exec.h API
 * (exec_register_builtin, etc.) and should not include this header
 * directly.
 *
 * The store uses open addressing with linear probing and a FNV-1a hash
 * of the command name.  It grows automatically when the load factor
 * exceeds a threshold.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include "exec_types_internal.h"
#include "miga/type_pub.h"
#include "miga/strlist.h"

/* ── Forward declarations ────────────────────────────────────────────────── */

/* ============================================================================
 * Entry
 * ============================================================================ */

/**
 * State of a hash-table slot.
 */
typedef enum builtin_slot_state_t
{
    BUILTIN_SLOT_EMPTY,    /**< Never used                             */
    BUILTIN_SLOT_OCCUPIED, /**< Contains a live entry                  */
    BUILTIN_SLOT_TOMBSTONE /**< Previously occupied, now deleted        */
} builtin_slot_state_t;

/**
 * A single entry in the builtin store.
 */
typedef struct builtin_entry_t
{
    builtin_slot_state_t state;
    uint32_t hash;               /**< Cached FNV-1a hash of the name  */
    char *name;                  /**< Heap-allocated copy of the name */
    miga_builtin_fn_t fn;             /**< Implementation (plain form), or NULL */
    miga_builtin_ex_fn_t ex_fn;       /**< Implementation with user data, or NULL */
    void *user_data;                  /**< Passed to ex_fn                 */
    miga_builtin_free_fn_t free_user_data; /**< Releases user_data, or NULL */
    char *provider;                   /**< Shown by type, or NULL          */
    char *synopsis;                   /**< Usage summary, or NULL          */
    miga_builtin_category_t category; /**< Special or regular              */
    bool is_host;                     /**< Defined by the embedding program */
    bool disabled;                    /**< A marker: NAME is not a builtin  */
} builtin_entry_t;

/* What builtin_store_define() installs under a name. */
typedef struct builtin_impl_t
{
    miga_builtin_fn_t fn;            /* one of fn and ex_fn */
    miga_builtin_ex_fn_t ex_fn;
    void *user_data;
    miga_builtin_free_fn_t free_user_data;
    const char *provider;            /* copied */
    const char *synopsis;            /* copied */
    miga_builtin_category_t category;
    bool is_host;
} builtin_impl_t;

/* ============================================================================
 * Store
 * ============================================================================ */

/**
 * The builtin store itself.
 */
typedef struct builtin_store_t
{
    builtin_entry_t *entries; /**< Hash table (open addressing)        */
    size_t capacity;          /**< Number of slots allocated           */
    size_t count;             /**< Number of live (OCCUPIED) entries    */
    size_t tombstones;        /**< Number of TOMBSTONE slots           */
} builtin_store_t;

/* ============================================================================
 * Lifecycle
 * ============================================================================ */

/**
 * Create a new, empty builtin store.
 * @return A new store, or NULL on allocation failure.
 */
builtin_store_t *builtin_store_create(void);

/**
 * Destroy a builtin store and free all associated memory.
 * Safe to call with a pointer to NULL.
 */
void builtin_store_destroy(builtin_store_t **store_ptr);

/* ============================================================================
 * Mutation
 * ============================================================================ */

/**
 * Register a builtin.
 *
 * If a builtin with the given name already exists, its function pointer
 * and category are replaced.
 *
 * @param store     The builtin store.
 * @param name      The command name (will be copied).
 * @param fn        The implementation function (must not be NULL).
 * @param category  Special or regular.
 * @return true on success, false on failure (NULL args, alloc failure).
 */
bool builtin_store_set(builtin_store_t *store, const char *name, miga_builtin_fn_t fn,
                       miga_builtin_category_t category);

/**
 * Remove a builtin by name.
 *
 * @return true if the builtin was found and removed, false otherwise.
 */
bool builtin_store_remove(builtin_store_t *store, const char *name);

/* Install IMPL under NAME, replacing (and releasing: free_user_data, unless
 * the user data is the same) whatever was there. */
bool builtin_store_define(builtin_store_t *store, const char *name, const builtin_impl_t *impl);

/* The builtin NAME, or NULL if there is none. The entry is valid until the
 * store is next changed. */
const builtin_entry_t *builtin_store_find(const builtin_store_t *store, const char *name);

/* Make NAME not a builtin: replace (and release) any definition with a
 * disabled marker, which setup leaves alone. */
bool builtin_store_disable(builtin_store_t *store, const char *name);

/* Call CALLBACK for every entry of the store, disabled markers included, in
 * no particular order. */
typedef void (*builtin_store_entry_fn_t)(const builtin_entry_t *entry, void *context);
void builtin_store_for_each_entry(const builtin_store_t *store, builtin_store_entry_fn_t callback,
                                  void *context);

/* True when the store has any entry for NAME, a disabled marker included. */
bool builtin_store_has_entry(const builtin_store_t *store, const char *name);

/**
 * Remove all entries from the store.
 */
void builtin_store_clear(builtin_store_t *store);

/* ============================================================================
 * Lookup
 * ============================================================================ */

/**
 * Check whether a builtin with the given name exists.
 */
bool builtin_store_has(const builtin_store_t *store, const char *name);

/**
 * Look up a builtin's function pointer by name.
 *
 * @return The function pointer, or NULL if not found.
 */
miga_builtin_fn_t builtin_store_get(const builtin_store_t *store, const char *name);

/**
 * Look up a builtin's function pointer and category.
 *
 * @param store         The builtin store.
 * @param name          The command name.
 * @param fn_out        If non-NULL, receives the function pointer.
 * @param category_out  If non-NULL, receives the category.
 * @return true if found, false otherwise.
 */
bool builtin_store_lookup(const builtin_store_t *store, const char *name, miga_builtin_fn_t *fn_out,
                          miga_builtin_category_t *category_out);

/* ============================================================================
 * Queries
 * ============================================================================ */

/**
 * Get the number of registered builtins.
 */
size_t builtin_store_count(const builtin_store_t *store);

/* ============================================================================
 * Iteration
 * ============================================================================ */

/**
 * Callback for iterating over all registered builtins.
 *
 * @param name      The builtin name.
 * @param fn        The function pointer.
 * @param category  Special or regular.
 * @param context   User-provided opaque pointer.
 */
typedef void (*builtin_store_iter_fn_t)(const char *name, miga_builtin_fn_t fn,
                                        miga_builtin_category_t category, void *context);

/**
 * Iterate over all registered builtins, calling the callback for each.
 * The iteration order is unspecified.
 */
void builtin_store_for_each(const builtin_store_t *store, builtin_store_iter_fn_t callback,
                            void *context);

/* ============================================================================
 * Stream Accessors
 * ============================================================================
 *
 * On POSIX and UCRT platforms, builtins use the standard stdin/stdout/stderr
 * file pointers directly.  On ISO C platforms (where fd-level redirection is
 * not available), the frame may carry overridden FILE* pointers that builtins
 * should use instead.  These accessors return the correct stream for the
 * current platform and frame.
 */

FILE *builtin_stdin(miga_frame_t *frame);
FILE *builtin_stdout(miga_frame_t *frame);
FILE *builtin_stderr(miga_frame_t *frame);

/**
 * Run the builtin FN as the utility NAME and return its exit status. Its
 * standard output is flushed afterwards: a write error (a closed descriptor, a
 * full device) is reported on standard error and makes the status at least 1,
 * as in other shells, so no builtin can fail to write silently.
 */
int builtin_run(miga_frame_t *frame, const builtin_entry_t *entry, const char *name, strlist_t *args);

/* ============================================================================
 * Default Builtin Registration
 * ============================================================================ */

/* A migash builtin, as listed in the library's table of defaults. */
typedef struct builtin_default_t
{
    const char *name;
    miga_builtin_fn_t fn;
    miga_builtin_category_t category;
} builtin_default_t;

/* The migash builtins, in the order of the table, and their number. */
const builtin_default_t *builtin_default_table(size_t *count);

/* The migash builtin NAME, or NULL if migash has none by that name. */
const builtin_default_t *builtin_default_find(const char *name);

/* True when NAME is a POSIX special builtin (which a host cannot replace or
 * remove). */
bool builtin_is_special_name(const char *name);

/* Install the migash builtins into STORE, leaving alone any name that is
 * already there (a builtin the host defined or disabled before setup). With
 * SPECIALS_ONLY, only the POSIX special builtins. */
bool builtins_init_default(builtin_store_t *store, bool specials_only);

#endif /* BUILTIN_STORE_H */
