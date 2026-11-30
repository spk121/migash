/**
 * exec_expander.c - Word expansion implementation
 *
 * Performs POSIX word expansion in the context of execution frames.
 */

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#ifdef _MSC_VER
#endif

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "arithmetic.h"
#include "exec_frame.h"
#include "miga/exec.h"
#include "exec_frame_expander.h"
#include "lexer.h"
#include "exec_types_internal.h"
#include "glob_util.h"
#include "logging.h"
#include "pattern_removal.h"
#include "miga/string_t.h"
#include "variable_store.h"
#include "miga/xalloc.h"

#ifdef MIGA_POSIX_API
#include <pwd.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

#ifdef MIGA_UCRT_API
#include <errno.h>
#include <io.h>
#endif

/* ============================================================================
 * Helper Functions
 * ============================================================================ */

/**
 * Get the IFS value from the frame, falling back to default.
 */
static string_t *get_ifs(miga_frame_t *frame)
{
    Expects_not_null(frame);

    string_t *ifs_var = NULL;
    if (frame_has_variable_cstr(frame, "IFS"))
    {
        ifs_var = frame_get_variable_cstr(frame, "IFS");
        /* If IFS is empty, this had to be an explicit choice by the user, since
         * it is initialized to <space><tab><newline> by default. So we intentionally
         * don't check it here. */
    }
    else
    {
        char *ifs_env = getenv("IFS");
        if (ifs_env)
        {
            ifs_var = string_create_from_cstr(ifs_env);
        }
        else
        {
            /* Default IFS is space, tab, newline */
            ifs_var = string_create_from_cstr(" \t\n");
        }
    }

    return ifs_var;
}

/**
 * Record the exit status from a command substitution.
 */
static void record_subst_status(miga_frame_t *frame, int raw_status)
{
    if (!frame)
        return;

#ifdef MIGA_POSIX_API
    int status;
    if (WIFEXITED(raw_status))
    {
        status = WEXITSTATUS(raw_status);
    }
    else if (WIFSIGNALED(raw_status))
    {
        status = 128 + WTERMSIG(raw_status);
    }
    else
    {
        status = raw_status;
    }
#else
    int status = raw_status;
#endif

    frame->last_exit_status = status;
    frame->subst_status_valid = true;
}

/**
 * Strip trailing newlines from a string (in-place modification via string API).
 */
static void strip_trailing_newlines(string_t *str)
{
    while (string_length(str) > 0)
    {
        char last = string_back(str);
        if (last == '\n' || last == '\r')
        {
            string_pop_back(str);
        }
        else
        {
            break;
        }
    }
}

/* ============================================================================
 * Tilde Expansion
 * ============================================================================ */

string_t *expand_tilde(miga_frame_t *frame, const string_t *username)
{
#ifdef MIGA_POSIX_API
    struct passwd *pw;

    if (username == NULL || string_length(username) == 0)
    {
        /* Expand ~ to current user's home */
        pw = getpwuid(getuid());
    }
    else
    {
        const char *uname = string_cstr(username);

        /* Check for special ~+ and ~- forms */
        if (strcmp(uname, "+") == 0)
        {
            /* ~+ expands to PWD */
            const char *pwd = frame ? variable_store_get_value_cstr(
                exec_frame_get_variables(frame), "PWD") : NULL;
            if (!pwd)
                pwd = getenv("PWD");
            if (pwd)
                return string_create_from_cstr(pwd);
            return NULL;
        }
        else if (strcmp(uname, "-") == 0)
        {
            /* ~- expands to OLDPWD */
            const char *oldpwd = frame ? variable_store_get_value_cstr(
                exec_frame_get_variables(frame), "OLDPWD") : NULL;
            if (!oldpwd)
                oldpwd = getenv("OLDPWD");
            if (oldpwd)
                return string_create_from_cstr(oldpwd);
            return NULL;
        }

        /* Expand ~username to specified user's home */
        pw = getpwnam(uname);
    }

    if (pw == NULL || pw->pw_dir == NULL)
    {
        return NULL;
    }

    return string_create_from_cstr(pw->pw_dir);

#elifdef MIGA_UCRT_API
    if (username == NULL || string_length(username) == 0)
    {
        /* Expand ~ to current user's home */
        const char *home = getenv("USERPROFILE");
        if (home == NULL)
        {
            home = getenv("HOME");
        }
        if (home != NULL)
        {
            return string_create_from_cstr(home);
        }
    }
    else
    {
        const char *uname = string_cstr(username);

        /* Check for special ~+ and ~- forms */
        if (strcmp(uname, "+") == 0)
        {
            const char *pwd = frame ? variable_store_get_value_cstr(
                exec_frame_get_variables(frame), "PWD") : NULL;
            if (!pwd)
                pwd = getenv("PWD");
            if (pwd)
                return string_create_from_cstr(pwd);
        }
        else if (strcmp(uname, "-") == 0)
        {
            const char *oldpwd = frame ? variable_store_get_value_cstr(
                exec_frame_get_variables(frame), "OLDPWD") : NULL;
            if (!oldpwd)
                oldpwd = getenv("OLDPWD");
            if (oldpwd)
                return string_create_from_cstr(oldpwd);
        }
    }
    /* ~username not supported on Windows */
    return NULL;

#else
    if (username == NULL || string_length(username) == 0)
    {
        /* ISO C: try HOME environment variable */
        const char *home = getenv("HOME");
        if (home != NULL)
        {
            return string_create_from_cstr(home);
        }
    }
    else
    {
        const char *uname = string_cstr(username);

        /* Check for special ~+ and ~- forms */
        if (strcmp(uname, "+") == 0)
        {
            const char *pwd = getenv("PWD");
            if (pwd)
                return string_create_from_cstr(pwd);
        }
        else if (strcmp(uname, "-") == 0)
        {
            const char *oldpwd = getenv("OLDPWD");
            if (oldpwd)
                return string_create_from_cstr(oldpwd);
        }
    }
    return NULL;
#endif
}

/* ============================================================================
 * Parameter Expansion
 * ============================================================================ */

/**
 * Get the value of a parameter (variable or special param).
 * Returns NULL if not set.
 */
static string_t *get_parameter_value(const miga_frame_t *frame, const string_t *name)
{
    if (!name || string_length(name) == 0)
    {
        return NULL;
    }

    const char *name_cstr = string_cstr(name);

    /* Check for special parameters first */
    string_t *special = expand_special_param(frame, name);
    if (special)
    {
        return special;
    }

    /* Look up in variable store */
    if (frame)
    {
        /* Check local variables first (if frame supports them) */
        const string_t *value = exec_frame_get_variable(frame, name);
        if (value)
        {
            return string_create_from(value);
        }
    }

    /* Fall back to environment */
    const char *env_val = getenv(name_cstr);
    if (env_val)
    {
        return string_create_from_cstr(env_val);
    }

    return NULL; /* Not set */
}

/**
 * Set a variable in the frame.
 */
static void set_parameter_value(miga_frame_t *frame, const string_t *name, const string_t *value)
{
    if (!frame || !name || !value)
        return;

    frame_set_variable(frame, name, value);
}

/**
 * Check if a parameter is set (even if empty).
 */
static bool is_parameter_set(miga_frame_t *frame, const string_t *name)
{
    string_t *value = get_parameter_value(frame, name);
    if (value)
    {
        string_destroy(&value);
        return true;
    }
    return false;
}

/**
 * Expand parameter with modifiers (${var:-word}, ${var#pattern}, etc.)
 * Despite looking like an accessor, this function may have side effects
 * (e.g., modifying the frame's last_exit_status or assigning variables for := modifier).
 */
static string_t *expand_parts_to_string(miga_frame_t *frame, const part_list_t *parts);

/**
 * Expand the word of ${var-word}, ${var:=word}, ${var:+word}, ${var:?word}.
 * The lexer keeps it as raw text; it undergoes tilde, parameter, command and
 * arithmetic expansion (and quote removal) like any word, with no field
 * splitting. Inside a double-quoted expansion the word behaves as if it were
 * double-quoted itself.
 */
static string_t *expand_text_as_dquoted(miga_frame_t *frame, const string_t *body,
                                        bool is_heredoc);
static part_list_t *tilde_expand_parts(miga_frame_t *frame, const part_list_t *parts,
                                       bool assignment);
static string_t *expand_parts_to_pattern(miga_frame_t *frame, const part_list_t *parts);

/* Characters that would end or split a word, or start a comment or an
 * assignment, if the raw text of a ${name<op>word} word were lexed as it is,
 * but that are ordinary characters inside the braces. */
static bool is_braced_word_break(char c)
{
    return c != '\0' && strchr(" \t\n;&|<>()=#", c) != NULL;
}

/* Lex a piece of a braced word that holds no break characters (outside
 * quotes and nested expansions) and append its parts to @p out. */
static void append_lexed_segment(part_list_t *out, const char *text, int len)
{
    if (len <= 0)
        return;
    string_t *seg = string_create_from_cstr_len(text, len);
    token_list_t *tokens = token_list_create();
    lex_status_t st = lex_cstr_to_tokens(string_cstr(seg), tokens);
    int ntok = token_list_size(tokens);
    if (st == LEX_OK && ntok >= 1 && token_get_type(token_list_get(tokens, 0)) == TOKEN_WORD &&
        (ntok == 1 || token_get_type(token_list_get(tokens, 1)) == TOKEN_EOF))
    {
        const part_list_t *parts = token_get_parts_const(token_list_get(tokens, 0));
        for (int i = 0; i < part_list_size(parts); i++)
            part_list_append(out, part_clone(part_list_get(parts, i)));
    }
    else
    {
        part_list_append(out, part_create_literal(seg));
    }
    token_list_destroy(&tokens);
    string_destroy(&seg);
}

/**
 * Turn the raw text of the word in ${name<op>word} into parts that remember
 * how each piece was quoted, as if it were lexed as an ordinary word in which
 * blanks and operator characters are not special.
 */
static part_list_t *lex_braced_word(const string_t *raw)
{
    part_list_t *out = part_list_create();
    const char *t = string_cstr(raw);
    int n = string_length(raw);
    int seg = 0;   /* start of the segment not yet lexed */
    int depth = 0; /* inside $( ), $(( )) or ${ } */
    int i = 0;

    while (i < n)
    {
        char c = t[i];
        if (c == '\\')
        {
            i += 2;
            continue;
        }
        if (c == '\'' || c == '`')
        {
            for (i++; i < n && t[i] != c; i++)
                if (c == '`' && t[i] == '\\')
                    i++;
            i++;
            continue;
        }
        if (c == '"')
        {
            for (i++; i < n && t[i] != '"'; i++)
                if (t[i] == '\\')
                    i++;
            i++;
            continue;
        }
        if (c == '$' && i + 1 < n && (t[i + 1] == '(' || t[i + 1] == '{'))
        {
            depth++;
            i += 2;
            continue;
        }
        if (depth > 0)
        {
            if (c == '(' || c == '{')
                depth++;
            else if (c == ')' || c == '}')
                depth--;
            i++;
            continue;
        }
        if (is_braced_word_break(c))
        {
            append_lexed_segment(out, t + seg, i - seg);
            string_t *lit = string_create_from_cstr_len(t + i, 1);
            part_list_append(out, part_create_literal(lit));
            string_destroy(&lit);
            seg = ++i;
            continue;
        }
        i++;
    }
    if (seg < n)
        append_lexed_segment(out, t + seg, n - seg);
    return out;
}

/* Lex a braced word and apply tilde expansion to its parts. */
static part_list_t *braced_word_parts(miga_frame_t *frame, const string_t *raw)
{
    part_list_t *parts = lex_braced_word(raw);
    part_list_t *tilded = tilde_expand_parts(frame, parts, false);
    if (tilded)
    {
        part_list_destroy(&parts);
        parts = tilded;
    }
    return parts;
}

/* Remove double-quote characters that are not escaped and not inside a
 * command substitution: inside a double-quoted ${name<op>word} they only
 * switch quoting off and on again, so for a word that is already treated as
 * double-quoted they need nothing more than removal. */
static string_t *strip_inner_dquotes(const string_t *raw)
{
    const char *t = string_cstr(raw);
    int n = string_length(raw);
    string_t *out = string_create();
    int depth = 0;
    bool in_backquote = false;
    for (int i = 0; i < n; i++)
    {
        char c = t[i];
        if (c == '\\' && i + 1 < n)
        {
            /* \} quotes the brace that would otherwise end the expansion;
             * the backslash is removed like the one in \" */
            if (t[i + 1] != '}' || depth > 0 || in_backquote)
                string_append_char(out, c);
            string_append_char(out, t[++i]);
            continue;
        }
        if (c == '`')
            in_backquote = !in_backquote;
        else if (c == '$' && i + 1 < n && t[i + 1] == '(')
        {
            depth++;
            string_append_char(out, c);
            string_append_char(out, t[++i]);
            continue;
        }
        else if (depth > 0 && c == '(')
            depth++;
        else if (depth > 0 && c == ')')
            depth--;
        else if (c == '"' && depth == 0 && !in_backquote)
            continue;
        string_append_char(out, c);
    }
    return out;
}

static string_t *expand_modifier_word(miga_frame_t *frame, const part_t *part)
{
    if (!part->word)
        return string_create();
    if (part_was_double_quoted(part))
    {
        string_t *body = strip_inner_dquotes(part->word);
        string_t *result = expand_text_as_dquoted(frame, body, false);
        string_destroy(&body);
        return result;
    }

    part_list_t *parts = braced_word_parts(frame, part->word);
    string_t *result = expand_parts_to_string(frame, parts);
    part_list_destroy(&parts);
    return result;
}

/* Expand the pattern of ${name#pattern} and friends. Quoting inside the
 * braces makes pattern characters literal even when the whole expansion is
 * double-quoted. */
static string_t *expand_removal_pattern(miga_frame_t *frame, const part_t *part)
{
    if (!part->word)
        return string_create();
    part_list_t *parts = braced_word_parts(frame, part->word);
    string_t *pattern = expand_parts_to_pattern(frame, parts);
    part_list_destroy(&parts);
    return pattern;
}

static string_t *expand_parameter_with_modifier(miga_frame_t *frame, const part_t *part)
{
    string_t *v = get_parameter_value(frame, part->param_name);
    bool is_set = (v != NULL);
    bool is_null = (v == NULL || string_length(v) == 0);
    /* ${var:-word} tests "unset or null"; ${var-word} tests "unset" only */
    bool missing = part->has_colon ? is_null : !is_set;

    switch (part->param_kind)
    {
    case PARAM_PLAIN:
        /* Simple parameter expansion */
        if (v)
        {
            return v;
        }
        /* set -u: an unset parameter (other than @ and *) is an error */
        if (frame && frame->opt_flags && frame->opt_flags->nounset && frame->executor)
        {
            frame_set_error_printf(frame, "%s: parameter not set", string_cstr(part->param_name));
            frame->executor->expansion_error = true;
        }
        return string_create();

    case PARAM_LENGTH:
        /* ${#var} - length of parameter */
        if (v)
        {
            int len = string_length(v);
            string_destroy(&v);
            return string_from_int(len);
        }
        return string_create_from_cstr("0");

    case PARAM_USE_DEFAULT:
        /* ${var:-word} / ${var-word} - substitute the expanded word */
        if (missing)
        {
            if (v)
                string_destroy(&v);
            return expand_modifier_word(frame, part);
        }
        return v;

    case PARAM_ASSIGN_DEFAULT:
        /* ${var:=word} / ${var=word} - assign the expanded word */
        if (missing)
        {
            if (v)
                string_destroy(&v);
            string_t *value = expand_modifier_word(frame, part);
            set_parameter_value(frame, part->param_name, value);
            return value;
        }
        return v;

    case PARAM_ERROR_IF_UNSET:
        /* ${var:?word} / ${var?word} - error with the expanded word */
        if (missing)
        {
            if (v)
                string_destroy(&v);
            string_t *msg = part->word ? expand_modifier_word(frame, part)
                                       : string_create_from_cstr("parameter null or not set");
            if (frame && frame->executor)
            {
                frame_set_error_printf(frame, "%s: %s", string_cstr(part->param_name),
                                       string_cstr(msg));
                frame->executor->expansion_error = true;
            }
            string_destroy(&msg);
            return string_create();
        }
        return v;

    case PARAM_USE_ALTERNATE:
        /* ${var:+word} / ${var+word} - substitute the word when present */
        if (!missing)
        {
            if (v)
                string_destroy(&v);
            return expand_modifier_word(frame, part);
        }
        if (v)
            string_destroy(&v);
        return string_create();

    case PARAM_REMOVE_SMALL_SUFFIX:
        /* ${var%pattern} - remove smallest matching suffix */
        if (v)
        {
            string_t *pattern = expand_removal_pattern(frame, part);
            if (string_length(pattern) > 0)
            {
                string_t *result = remove_suffix_smallest(v, pattern);
                string_destroy(&pattern);
                string_destroy(&v);
                return result;
            }
            string_destroy(&pattern);
            return v;
        }
        return string_create();

    case PARAM_REMOVE_LARGE_SUFFIX:
        /* ${var%%pattern} - remove largest matching suffix */
        if (v)
        {
            string_t *pattern = expand_removal_pattern(frame, part);
            if (string_length(pattern) > 0)
            {
                string_t *result = remove_suffix_largest(v, pattern);
                string_destroy(&pattern);
                string_destroy(&v);
                return result;
            }
            string_destroy(&pattern);
            return v;
        }
        return string_create();

    case PARAM_REMOVE_SMALL_PREFIX:
        /* ${var#pattern} - remove smallest matching prefix */
        if (v)
        {
            string_t *pattern = expand_removal_pattern(frame, part);
            if (string_length(pattern) > 0)
            {
                string_t *result = remove_prefix_smallest(v, pattern);
                string_destroy(&pattern);
                string_destroy(&v);
                return result;
            }
            string_destroy(&pattern);
            return v;
        }
        return string_create();

    case PARAM_REMOVE_LARGE_PREFIX:
        /* ${var##pattern} - remove largest matching prefix */
        if (v)
        {
            string_t *pattern = expand_removal_pattern(frame, part);
            if (string_length(pattern) > 0)
            {
                string_t *result = remove_prefix_largest(v, pattern);
                string_destroy(&pattern);
                string_destroy(&v);
                return result;
            }
            string_destroy(&pattern);
            return v;
        }
        return string_create();

    case PARAM_INDIRECT:
        /* ${!var} - indirect expansion */
        /* First, get the value of the named variable */
        if (v)
        {
            /* The value contains the name of another variable */
            /* Now expand that variable */
            string_t *indirect_value = get_parameter_value(frame, v);
            string_destroy(&v);

            if (indirect_value)
            {
                return indirect_value;
            }
            return string_create();
        }
        else
        {
            /* Variable not set, return empty */
            return string_create();
        }

    default:
        return string_create();
    }
}

string_t *expand_parameter(miga_frame_t *frame, const string_t *name)
{
    if (!name || string_length(name) == 0)
    {
        return string_create();
    }

    string_t *value = get_parameter_value(frame, name);
    if (value)
    {
        return value;
    }

    return string_create(); /* Empty string if not set */
}

string_t *expand_special_param(const miga_frame_t *frame, const string_t *name)
{
    if (!name || string_length(name) == 0)
    {
        return NULL;
    }

    const char *n = string_cstr(name);

    /* Single character special parameters */
    if (string_length(name) == 1)
    {
        switch (n[0])
        {
        case '?':
            /* Exit status of last command */
            if (frame)
            {
                return string_from_int(frame->last_exit_status);
            }
            return string_create_from_cstr("0");

        case '$':
            /* PID of shell */
            if (frame && frame->executor)
            {
                return string_from_int(frame->executor->shell_pid);
            }
            return string_create_from_cstr("0");

        case '!':
            /* PID of last background job */
            /* Unset until a background job has been started */
            if (frame && frame->executor->last_background_pid_set)
                return string_from_int(frame->executor->last_background_pid);
            return NULL;

        case '#':
            /* Number of positional parameters */
            if (frame && frame->positional_params)
            {
                int count = positional_params_count(frame->positional_params);
                return string_from_int(count);
            }
            return string_create_from_cstr("0");

        case '@':
        case '*': {
            /* All positional parameters as one string, for contexts with no
             * field splitting (x=$*, "${*:-w}"). $* joins them with the first
             * character of IFS: a space when IFS is unset, nothing when it is
             * empty. Field-splitting contexts and "$@" and "$*" themselves are
             * handled by expand_parts_to_fields(). */
            if (!frame || !frame->positional_params)
                return string_create();
            if (n[0] == '@')
                return positional_params_get_all_joined(frame->positional_params, ' ');
            string_t *ifs_name = string_create_from_cstr("IFS");
            const string_t *ifs = exec_frame_get_variable(frame, ifs_name);
            string_destroy(&ifs_name);
            if (ifs && string_length(ifs) == 0)
            {
                strlist_t *all = positional_params_get_all(frame->positional_params);
                string_t *joined = string_create();
                for (int j = 0; j < strlist_size(all); j++)
                    string_append(joined, strlist_at(all, j));
                strlist_destroy(&all);
                return joined;
            }
            return positional_params_get_all_joined(frame->positional_params,
                                                    ifs ? string_cstr(ifs)[0] : ' ');
        }

        case '-': {
            /* Current option flags, in the order of the set utility's letters */
            string_t *flags = string_create();
            const exec_opt_flags_t *o = frame ? frame->opt_flags : NULL;
            if (o)
            {
                if (o->allexport) string_append_char(flags, 'a');
                if (o->noclobber) string_append_char(flags, 'C');
                if (o->errexit) string_append_char(flags, 'e');
                if (o->noglob) string_append_char(flags, 'f');
                if (o->noexec) string_append_char(flags, 'n');
                if (o->nounset) string_append_char(flags, 'u');
                if (o->verbose) string_append_char(flags, 'v');
                if (o->xtrace) string_append_char(flags, 'x');
            }
            if (frame && frame->executor && frame->executor->is_interactive)
                string_append_char(flags, 'i');
            return flags;
        }

        case '0':
            /* Shell or script name */
            if (frame && frame->positional_params)
            {
                const string_t *arg0 = positional_params_get_arg0(frame->positional_params);
                if (arg0)
                {
                    return string_create_from(arg0);
                }
            }
            return string_create_from_cstr("miga");
        }
    }

    /* Check for numeric positional parameters ($1, $2, ...) */
    char *endptr;
    long n_val = strtol(n, &endptr, 10);
    if (*endptr == '\0' && n_val >= 0)
    {
        if (frame && frame->positional_params)
        {
            if (n_val == 0)
            {
                const string_t *arg0 = positional_params_get_arg0(frame->positional_params);
                return arg0 ? string_create_from(arg0) : string_create();
            }
            else
            {
                const string_t *param = positional_params_get(frame->positional_params, (int)n_val);
                if (param)
                    return string_create_from(param);
                /* Unset positional parameter: NULL lets set -u see it */
                return NULL;
            }
        }
        return string_create();
    }

    return NULL; /* Not a special parameter */
}

bool is_special_param(const string_t *name)
{
    if (!name || string_length(name) == 0)
    {
        return false;
    }

    const char *n = string_cstr(name);

    /* Single character specials */
    if (string_length(name) == 1)
    {
        switch (n[0])
        {
        case '?':
        case '$':
        case '!':
        case '#':
        case '@':
        case '*':
        case '-':
        case '0':
            return true;
        }
    }

    /* Numeric positional parameters */
    char *endptr;
    strtol(n, &endptr, 10);
    return (*endptr == '\0');
}

/* ============================================================================
 * Command Substitution
 * ============================================================================ */

string_t *expand_command_subst(miga_frame_t *frame, const string_t *command)
{
#ifdef MIGA_POSIX_API
    const char *cmd = string_cstr(command);
    if (cmd == NULL || *cmd == '\0')
    {
        record_subst_status(frame, 0);
        return string_create();
    }

    /* POSIX 2.6.3: the command is executed in a subshell environment. Fork,
     * run it through this shell's own executor in the child with stdout
     * connected to a pipe, and collect the output in the parent. Running it
     * in-process (rather than popen(3), which uses /bin/sh) keeps shell
     * functions, aliases, unexported variables and builtins visible. */
    int fds[2];
    if (pipe(fds) == -1)
    {
        log_error("expand_command_subst: pipe failed: %s", strerror(errno));
        record_subst_status(frame, 1 << 8);
        return string_create();
    }

    fflush(stdout);
    fflush(stderr);

    fflush(stdout);
    fflush(stderr);
    pid_t pid = fork();
    if (pid < 0)
    {
        log_error("expand_command_subst: fork failed: %s", strerror(errno));
        close(fds[0]);
        close(fds[1]);
        record_subst_status(frame, 1 << 8);
        return string_create();
    }

    if (pid == 0)
    {
        /* Child: stdout goes to the pipe. */
        exec_child_signals(frame->executor, false);
        close(fds[0]);
        if (fds[1] != STDOUT_FILENO)
        {
            dup2(fds[1], STDOUT_FILENO);
            close(fds[1]);
        }

        /* The command runs in a subshell environment: traps that are not
         * ignored are reset, and popping the frame runs an EXIT trap set by
         * the command itself (its output goes into the substitution). */
        miga_exec_t *executor = frame->executor;
        miga_frame_t *sub = exec_frame_push(frame, EXEC_FRAME_SUBSHELL, executor, NULL);
        parse_session_t *session = exec_create_parse_session(executor);
        miga_exec_status_t st = MIGA_EXEC_STATUS_ERROR;
        if (session)
            st = exec_frame_string_core(sub, cmd, session);
        if (st == MIGA_EXEC_STATUS_ERROR)
        {
            /* A shell error ends the substitution: report it as the top
             * level would, with a failure status */
            const char *err = exec_get_error_cstr(executor);
            if (err && err[0])
            {
                fprintf(stderr, "%s: %s\n", string_cstr(executor->shell_name), err);
                exec_clear_error(executor);
            }
            if (executor->last_exit_status == 0 || executor->last_exit_status == 1)
                executor->last_exit_status = 2;
        }
        sub->last_exit_status = executor->last_exit_status;
        exec_frame_pop(&sub);
        executor->last_exit_status = frame->last_exit_status;

        int code = executor->last_exit_status & 0xff;
        if (st == MIGA_EXEC_STATUS_INCOMPLETE)
        {
            /* syntax error: unterminated input */
            fprintf(stderr, "%s: syntax error: unexpected end of file in command substitution\n",
                    string_cstr(executor->shell_name));
            code = 2;
        }
        else if (st != MIGA_EXEC_STATUS_OK && st != MIGA_EXEC_STATUS_EXIT &&
                 st != MIGA_EXEC_STATUS_EMPTY && code == 0)
            code = 1;

        /* Flush only the output streams. fflush(NULL) would also flush the
         * stream the parent is reading the script from, and on a C library
         * that implements POSIX fflush() for input streams (newer glibc) that
         * moves the file offset the parent shares with this child back to the
         * child's read position, so the parent re-reads script text. */
        fflush(stdout);
        fflush(stderr);
        _exit(code);
    }

    /* Parent: read everything the child writes. */
    close(fds[1]);
    string_t *output = string_create();
    char buffer[4096];
    for (;;)
    {
        ssize_t n = read(fds[0], buffer, sizeof(buffer));
        if (n > 0)
        {
            string_append_data(output, buffer, (int)n);
            continue;
        }
        if (n < 0 && errno == EINTR)
            continue;
        break;
    }
    close(fds[0]);

    int wstatus = 0;
    pid_t waited;
    do
    {
        waited = waitpid(pid, &wstatus, 0);
    } while (waited < 0 && errno == EINTR);
    record_subst_status(frame, waited < 0 ? (1 << 8) : wstatus);

    /* Strip trailing newlines per POSIX */
    strip_trailing_newlines(output);

    return output;

#elifdef MIGA_UCRT_API
    const char *cmd = string_cstr(command);
    if (cmd == NULL || *cmd == '\0')
    {
        record_subst_status(frame, 0);
        return string_create();
    }

    FILE *pipe = _popen(cmd, "r");
    if (pipe == NULL)
    {
        log_error("expand_command_subst: _popen failed for '%s'", cmd);
        record_subst_status(frame, 1);
        return string_create();
    }

    string_t *output = string_create();
    char buffer[256];

    while (fgets(buffer, sizeof(buffer), pipe) != NULL)
    {
        string_append_cstr(output, buffer);
    }

    int exit_code = _pclose(pipe);
    record_subst_status(frame, exit_code);

    strip_trailing_newlines(output);

    return output;

#else
    /* ISO C: no portable way to capture command output */
    (void)command;
    record_subst_status(frame, 0);
    return string_create();
#endif
}

/* ============================================================================
 * Arithmetic Expansion
 * ============================================================================ */

string_t *expand_arithmetic(miga_frame_t *frame, const string_t *expression)
{
    if (!expression)
    {
        return string_create_from_cstr("0");
    }

    if (!frame)
    {
        log_warn("expand_arithmetic: no frame available");
        return string_create_from_cstr("0");
    }

    /* Use the arithmetic module to evaluate the expression */
    ArithmeticResult result = arithmetic_evaluate(frame, expression);

    if (result.failed)
    {
        /* An arithmetic error is an expansion error: the command is not
         * run, and a non-interactive shell exits (POSIX 2.8.1). */
        if (frame->executor)
        {
            frame_set_error_printf(frame, "arithmetic expansion: %s",
                                   result.error ? string_cstr(result.error) : "error");
            frame->executor->expansion_error = true;
        }
        else
        {
            log_error("Arithmetic expansion error: %s",
                      result.error ? string_cstr(result.error) : "unknown error");
        }
        arithmetic_result_free(&result);
        frame->last_exit_status = 2;
        return string_create_from_cstr("0");
    }

    string_t *value = string_from_long(result.value);
    arithmetic_result_free(&result);
    return value;
}

/* ============================================================================
 * Field Splitting
 * ============================================================================ */

/**
 * Check if a character is IFS whitespace (space, tab, newline).
 */
static bool is_ifs_whitespace(char c)
{
    return c == ' ' || c == '\t' || c == '\n';
}

/**
 * Check if a character is in the IFS string.
 */
static bool is_ifs_char(char c, const char *ifs)
{
    for (const char *p = ifs; *p; p++)
    {
        if (*p == c)
            return true;
    }
    return false;
}

/**
 * POSIX-compliant field splitting.
 *
 * Rules:
 * 1. If IFS is null (empty), no splitting occurs
 * 2. IFS whitespace (space/tab/newline) at start/end is ignored
 * 3. Consecutive IFS whitespace is treated as a single delimiter
 * 4. Non-whitespace IFS characters create empty fields
 * 5. IFS whitespace adjacent to non-whitespace IFS is ignored
 * 6. If the result contains only IFS whitespace, produce zero words (empty list)
 */
strlist_t *expand_field_split(miga_frame_t *frame, const string_t *text)
{
    Expects_not_null(frame);
    Expects_not_null(text);

    strlist_t *fields = strlist_create();

    if (string_empty(text))
        return fields;

    string_t *ifs = get_ifs(frame);
    if (string_empty(ifs))
    {
        // Empty IFS: no splitting, whole text is one field
        strlist_push_back(fields, text);
        string_destroy(&ifs);
        return fields;
    }

    // Split IFS into whitespace and non-whitespace parts for efficient searching
    string_t *ifs_ws = string_create();
    string_t *ifs_nws = string_create();
    for (int k = 0; k < string_length(ifs); k++)
    {
        char c = string_at(ifs, k);
        if (is_ifs_whitespace(c))
            string_append_char(ifs_ws, c);
        else
            string_append_char(ifs_nws, c);
    }

    int len = string_length(text);
    int i = 0;

    // 1. Skip all leading IFS whitespace (never produces fields)
    if (!string_empty(ifs_ws))
    {
        i = string_find_first_not_of_at(text, ifs_ws, 0);
        if (i == -1)
        {
            // Entire input is IFS whitespace → zero fields
            goto cleanup;
        }
    }
    // Now i is either at a non-IFS char or at a hard (non-ws) delimiter

    while (i < len)
    {
        // 2. Collect the field: all characters until any IFS char
        int field_start = i;
        int field_end = string_find_first_of_at(text, ifs, i);
        if (field_end == -1)
            field_end = len;

        string_t *field = string_create_from_range(text, field_start, field_end);
        strlist_move_push_back(fields, &field);

        i = field_end;
        if (i >= len)
            break;

        // 3. Consume the delimiter sequence
        //    - Skip all following IFS whitespace (collapsed)
        //    - Handle each non-whitespace IFS char as a separate delimiter (empty fields)
        bool in_delimiter = true;
        while (in_delimiter && i < len)
        {
            // Skip whitespace part of delimiter
            if (!string_empty(ifs_ws))
            {
                int after_ws = string_find_first_not_of_at(text, ifs_ws, i);
                if (after_ws != -1)
                    i = after_ws;
                else
                {
                    // Only trailing whitespace left → done, no trailing empty from ws-only
                    goto cleanup;
                }
            }

            // Now handle zero or more consecutive hard delimiters
            while (i < len && string_find_first_of_at(text, ifs_nws, i) == i)
            {
                // Consume this hard delimiter
                i++;

                // After each hard delimiter, we conceptually "end" a field.
                // If we're at end or followed by more delimiters → empty field
                if (i >= len || string_find_first_of_at(text, ifs, i) == i)
                {
                    string_t *empty = string_create();
                    strlist_move_push_back(fields, &empty);
                }
                else
                {
                    // Next is start of real field → stop consuming delimiters
                    in_delimiter = false;
                    break;
                }
            }

            // If we didn't hit another hard delimiter and whitespace is done,
            // we're at the start of the next field (or end)
            if (i < len && string_find_first_of_at(text, ifs, i) != i)
                in_delimiter = false;
        }
    }

cleanup:
    string_destroy(&ifs);
    string_destroy(&ifs_ws);
    string_destroy(&ifs_nws);
    return fields;
}

/* ============================================================================
 * Pathname Expansion
 * ============================================================================ */

strlist_t *expand_pathname(miga_frame_t *frame, const string_t *pattern)
{
    (void)frame; /* May use frame for noglob check in future */

    strlist_t *matches = glob_util_expand_path(pattern);

    if (matches && strlist_size(matches) > 0)
    {
        return matches;
    }

    /* No matches: return original pattern */
    if (matches)
    {
        strlist_destroy(&matches);
    }

    strlist_t *result = strlist_create();
    strlist_push_back(result, pattern);
    return result;
}

/* ============================================================================
 * Part Expansion (Internal)
 * ============================================================================ */

/**
 * Expand a single token part.
 * This function may have side effects
 * (e.g., modifying the frame's last_exit_status or assigning variables for := modifier).
 */
static string_t *expand_part(miga_frame_t *frame, const part_t *part)
{
    switch (part->type)
    {
    case PART_LITERAL:
        return string_create_from(part->text);

    case PART_PARAMETER:
        /* Use the full parameter expansion with modifiers */
        return expand_parameter_with_modifier(frame, part);

    case PART_COMMAND_SUBST: {
        /* The lexer stores the raw command text in part->text. (Older code
         * produced nested tokens instead; join them if that is all we have.) */
        if (part->text && string_length(part->text) > 0)
            return expand_command_subst(frame, part->text);

        string_t *cmd = string_create();
        int len = part->nested ? token_list_size(part->nested) : 0;
        for (int i = 0; i < len; i++)
        {
            const token_t *t = token_list_get(part->nested, i);
            string_t *ts = token_to_string(t);
            string_append(cmd, ts);
            string_destroy(&ts);
            if (i < token_list_size(part->nested) - 1)
            {
                string_append_cstr(cmd, " ");
            }
        }
        string_t *result = expand_command_subst(frame, cmd);
        string_destroy(&cmd);
        return result;
    }

    case PART_ARITHMETIC:
        return expand_arithmetic(frame, part->text);

    case PART_TILDE:
        /* tilde_expand_parts() stored the expanded home directory here */
        return string_create_from(part->text);

    default:
        return string_create();
    }
}

/* ============================================================================
 * Tilde expansion (POSIX 2.6.1)
 * ============================================================================
 * A tilde-prefix is an unquoted '~' at the beginning of a word, or (in an
 * assignment value) following an unquoted ':', together with the characters
 * up to the first unquoted '/' (or ':' in an assignment). If every character
 * of the prefix is literal the prefix is replaced by $HOME (plain ~) or the
 * named user's home directory; otherwise the word is left alone. The result
 * becomes a PART_TILDE part, which is never field-split or globbed.
 */

static string_t *tilde_home(miga_frame_t *frame, const string_t *name)
{
    if (string_length(name) == 0)
    {
        if (frame && frame_has_variable_cstr(frame, "HOME"))
        {
            string_t *home = frame_get_variable_cstr(frame, "HOME");
            if (home && string_length(home) > 0)
                return home;
            /* HOME set but empty: "~/x" becomes "/x" like dash */
            if (home)
                return home;
        }
        const char *env = getenv("HOME");
        if (env)
            return string_create_from_cstr(env);
        /* HOME unset: unspecified by POSIX; leave the tilde alone (dash) */
        return NULL;
    }
    return expand_tilde(frame, name);
}

static part_list_t *tilde_expand_parts(miga_frame_t *frame, const part_list_t *parts,
                                       bool assignment)
{
    int n = part_list_size(parts);
    part_list_t *out = NULL;

    for (int i = 0; i < n; i++)
    {
        const part_t *part = part_list_get(parts, i);
        bool literal = part->type == PART_LITERAL && !part->was_single_quoted &&
                       !part->was_double_quoted && part->text;
        if (!literal || (i > 0 && !assignment))
        {
            if (out)
                part_list_append(out, part_clone(part));
            continue;
        }

        const char *text = string_cstr(part->text);
        int len = string_length(part->text);
        string_t *pending = string_create(); /* literal text not yet emitted */
        bool changed = false;

        int pos = 0;
        while (pos < len)
        {
            bool candidate = text[pos] == '~' &&
                             ((pos == 0 && i == 0) || (assignment && pos > 0 && text[pos - 1] == ':'));
            if (!candidate)
            {
                string_append_char(pending, text[pos++]);
                continue;
            }
            int end = pos + 1;
            while (end < len && text[end] != '/' && !(assignment && text[end] == ':'))
                end++;
            if (end == len && i < n - 1)
            {
                /* The prefix runs into a quoted or expanded part: no expansion */
                string_append_char(pending, text[pos++]);
                continue;
            }
            string_t *name = string_create_from_cstr_len(text + pos + 1, end - pos - 1);
            string_t *home = tilde_home(frame, name);
            string_destroy(&name);
            if (!home)
            {
                string_append_char(pending, text[pos++]);
                continue;
            }
            if (!out)
            {
                out = part_list_create();
                for (int k = 0; k < i; k++)
                    part_list_append(out, part_clone(part_list_get(parts, k)));
            }
            if (string_length(pending) > 0)
                part_list_append(out, part_create_literal(pending));
            string_clear(pending);
            part_list_append(out, part_create_tilde(home));
            string_destroy(&home);
            changed = true;
            pos = end;
        }

        if (changed)
        {
            if (string_length(pending) > 0)
                part_list_append(out, part_create_literal(pending));
        }
        else if (out)
            part_list_append(out, part_clone(part));
        string_destroy(&pending);
    }
    return out;
}

/**
 * Expand all parts of a token to a single string.
 * Respects quoting: single-quoted parts are literal, double-quoted allow expansion.
 * May have side effects from parameter expansions with modifiers.
 */
static string_t *expand_parts_to_string(miga_frame_t *frame, const part_list_t *parts)
{
    Expects_not_null(frame);
    Expects_not_null(parts);

    string_t *result = string_create();

    for (int i = 0; i < part_list_size(parts); i++)
    {
        const part_t *part = part_list_get(parts, i);

        /* Single-quoted parts: no expansion, literal text */
        if (part->was_single_quoted && part->type == PART_LITERAL)
        {
            string_append(result, part->text);
            continue;
        }

        /* Expand the part */
        string_t *expanded = expand_part(frame, part);

        if (expanded)
        {
            string_append(result, expanded);
            string_destroy(&expanded);
        }
    }

    return result;
}

/* ============================================================================
 * Field builder: word expansion into fields (POSIX 2.6.5 / 2.6.6)
 * ============================================================================
 * A word's parts are appended to a field in progress. The result of an
 * UNQUOTED parameter expansion, command substitution or arithmetic expansion
 * is field-split with IFS as it is appended: its first piece completes the
 * field in progress, the following pieces become fields of their own, and its
 * last piece starts the next field. Quoted text and tilde results are never
 * split. Each field remembers whether it received unquoted pattern characters
 * (* ? [), because only those fields undergo pathname expansion.
 */

typedef struct
{
    strlist_t *fields;
    bool *glob;        /* per field: contains unquoted * ? [ */
    int glob_cap;
    strlist_t *patterns; /* per field: the pattern for pathname expansion */
    string_t *current; /* field in progress */
    string_t *current_pattern; /* the same, with quoted * ? [ \ escaped */
    bool has_content;  /* current must be emitted even if empty ("" or quoted) */
    bool current_glob;
} field_builder_t;

static void fb_init(field_builder_t *fb)
{
    fb->fields = strlist_create();
    fb->glob = NULL;
    fb->glob_cap = 0;
    fb->patterns = strlist_create();
    fb->current = string_create();
    fb->current_pattern = string_create();
    fb->has_content = false;
    fb->current_glob = false;
}

static void fb_push_current(field_builder_t *fb)
{
    int n = strlist_size(fb->fields);
    if (n >= fb->glob_cap)
    {
        fb->glob_cap = fb->glob_cap ? fb->glob_cap * 2 : 8;
        fb->glob = xrealloc(fb->glob, (size_t)fb->glob_cap * sizeof(bool));
    }
    fb->glob[n] = fb->current_glob;
    strlist_move_push_back(fb->fields, &fb->current);
    strlist_move_push_back(fb->patterns, &fb->current_pattern);
    fb->current = string_create();
    fb->current_pattern = string_create();
    fb->has_content = false;
    fb->current_glob = false;
}

static bool is_glob_char(char c)
{
    return c == '*' || c == '?' || c == '[';
}

/* Quoted text, or an expansion result that must not be split or globbed. */
static void fb_append_quoted(field_builder_t *fb, const string_t *text)
{
    string_append(fb->current, text);
    /* In the pattern, quoted pattern characters match only themselves */
    for (int i = 0; i < string_length(text); i++)
    {
        char c = string_at(text, i);
        if (is_glob_char(c) || c == '\\')
            string_append_char(fb->current_pattern, '\\');
        string_append_char(fb->current_pattern, c);
    }
    fb->has_content = true;
}

/* Unquoted literal text: not split (it is not an expansion result), but
 * pattern characters in it make the field a candidate for globbing. */
static void fb_append_literal(field_builder_t *fb, const string_t *text)
{
    for (int i = 0; i < string_length(text); i++)
        if (is_glob_char(string_at(text, i)))
            fb->current_glob = true;
    string_append(fb->current, text);
    string_append(fb->current_pattern, text);
    fb->has_content = true;
}

static bool ifs_contains(const string_t *ifs, char c)
{
    const char *p = string_cstr(ifs);
    for (int i = 0; i < string_length(ifs); i++)
        if (p[i] == c)
            return true;
    return false;
}

/* The result of an unquoted expansion: split with IFS while appending. */
static void fb_append_unquoted_expansion(field_builder_t *fb, const string_t *text,
                                         const string_t *ifs)
{
    const char *t = string_cstr(text);
    int n = string_length(text);
    int i = 0;

    while (i < n)
    {
        char c = t[i];
        bool is_ifs = string_length(ifs) > 0 && ifs_contains(ifs, c);

        if (is_ifs && is_ifs_whitespace(c))
        {
            /* A run of IFS whitespace: skip it. It delimits the field in
             * progress (if there is one), and whitespace next to a
             * non-whitespace delimiter belongs to that delimiter. */
            while (i < n && ifs_contains(ifs, t[i]) && is_ifs_whitespace(t[i]))
                i++;
            if (i < n && ifs_contains(ifs, t[i]))
                continue; /* let the non-whitespace delimiter terminate it */
            if (fb->has_content)
                fb_push_current(fb);
            continue;
        }

        if (is_ifs)
        {
            /* Non-whitespace delimiter: ends the field in progress, even if
             * it is empty ("a::b" gives a, empty, b), then eats trailing
             * IFS whitespace. A delimiter at the very end produces no extra
             * field because the empty field it starts has no content. */
            i++;
            fb_push_current(fb);
            while (i < n && ifs_contains(ifs, t[i]) && is_ifs_whitespace(t[i]))
                i++;
            continue;
        }

        if (is_glob_char(c))
            fb->current_glob = true;
        string_append_char(fb->current, c);
        string_append_char(fb->current_pattern, c);
        fb->has_content = true;
        i++;
    }
}

/* Append the expansions of @p parts to the field builder. With @p in_word,
 * the parts come from the word of an unquoted ${name-word}, whose unquoted
 * literal text is split like the result of an expansion. */
static void fb_append_parts(miga_frame_t *frame, field_builder_t *fb, const part_list_t *parts,
                            const string_t *ifs, bool in_word)
{
    for (int i = 0; i < part_list_size(parts); i++)
    {
        const part_t *part = part_list_get(parts, i);
        bool quoted = part->was_single_quoted || part->was_double_quoted;

        bool quoted_special = part->type == PART_PARAMETER && part->param_kind == PARAM_PLAIN &&
                              part->was_double_quoted && part->param_name &&
                              string_length(part->param_name) == 1;
        bool quoted_at = quoted_special && string_cstr(part->param_name)[0] == '@';
        if (!quoted_at && part->type == PART_PARAMETER && part->was_double_quoted &&
            part->param_name && string_compare_cstr(part->param_name, "@") == 0 &&
            (part->param_kind == PARAM_USE_DEFAULT || part->param_kind == PARAM_ASSIGN_DEFAULT ||
             part->param_kind == PARAM_ERROR_IF_UNSET))
        {
            /* "${@-word}" and the like: when the parameters are used rather
             * than the word, they give one field each, as "$@" does */
            string_t *v = get_parameter_value(frame, part->param_name);
            bool missing = part->has_colon ? (v == NULL || string_length(v) == 0) : v == NULL;
            if (v)
                string_destroy(&v);
            quoted_at = !missing;
        }
        bool quoted_star = quoted_special && string_cstr(part->param_name)[0] == '*';

        if (quoted_star)
        {
            /* "$*": one field, parameters joined with the first character of
             * IFS (a space when IFS is unset, nothing when it is empty). */
            strlist_t *all = frame && frame->positional_params
                                 ? positional_params_get_all(frame->positional_params)
                                 : strlist_create();
            string_t *sep = string_create_from_cstr(" ");
            if (frame && frame_has_variable_cstr(frame, "IFS"))
            {
                string_t *ifs_var = frame_get_variable_cstr(frame, "IFS");
                string_clear(sep);
                if (string_length(ifs_var) > 0)
                    string_append_char(sep, string_cstr(ifs_var)[0]);
                string_destroy(&ifs_var);
            }
            string_t *joined = string_create();
            for (int j = 0; j < strlist_size(all); j++)
            {
                if (j > 0)
                    string_append(joined, sep);
                string_append(joined, strlist_at(all, j));
            }
            fb_append_quoted(fb, joined);
            string_destroy(&joined);
            string_destroy(&sep);
            strlist_destroy(&all);
            continue;
        }

        if (quoted_at)
        {
            /* "$@": one field per parameter; none at all when there are no
             * parameters and nothing else in the word. */
            strlist_t *all = frame && frame->positional_params
                                 ? positional_params_get_all(frame->positional_params)
                                 : strlist_create();
            int n = strlist_size(all);
            for (int j = 0; j < n; j++)
            {
                fb_append_quoted(fb, strlist_at(all, j));
                if (j < n - 1)
                    fb_push_current(fb);
            }
            strlist_destroy(&all);
            continue;
        }

        bool unquoted_all = !quoted && part->type == PART_PARAMETER &&
                            part->param_kind == PARAM_PLAIN && part->param_name &&
                            (string_compare_cstr(part->param_name, "@") == 0 ||
                             string_compare_cstr(part->param_name, "*") == 0);
        if (unquoted_all)
        {
            /* Unquoted $@ or $*: each parameter is split on its own, and the
             * boundary between two parameters always delimits a field. */
            strlist_t *all = frame && frame->positional_params
                                 ? positional_params_get_all(frame->positional_params)
                                 : strlist_create();
            int n = strlist_size(all);
            for (int j = 0; j < n; j++)
            {
                if (j > 0 && fb->has_content)
                    fb_push_current(fb);
                fb_append_unquoted_expansion(fb, strlist_at(all, j), ifs);
            }
            strlist_destroy(&all);
            continue;
        }

        if (part->type == PART_LITERAL)
        {
            if (quoted)
                fb_append_quoted(fb, part->text);
            else if (in_word)
                fb_append_unquoted_expansion(fb, part->text, ifs);
            else
                fb_append_literal(fb, part->text);
            continue;
        }

        if (!quoted && part->type == PART_PARAMETER && part->word &&
            (part->param_kind == PARAM_USE_DEFAULT || part->param_kind == PARAM_USE_ALTERNATE))
        {
            /* Unquoted ${name-word} or ${name+word}: when the word is used,
             * its quoted pieces stay unsplit and the rest is split. */
            string_t *v = get_parameter_value(frame, part->param_name);
            bool missing = part->has_colon ? (v == NULL || string_length(v) == 0) : v == NULL;
            bool use_word = part->param_kind == PARAM_USE_DEFAULT ? missing : !missing;
            if (use_word)
            {
                part_list_t *word_parts = braced_word_parts(frame, part->word);
                fb_append_parts(frame, fb, word_parts, ifs, true);
                part_list_destroy(&word_parts);
            }
            else if (v && part->param_kind == PARAM_USE_DEFAULT)
                fb_append_unquoted_expansion(fb, v, ifs);
            if (v)
                string_destroy(&v);
            continue;
        }

        string_t *expanded = expand_part(frame, part);
        if (!expanded)
            continue;
        if (quoted || part->type == PART_TILDE)
            fb_append_quoted(fb, expanded);
        else
            fb_append_unquoted_expansion(fb, expanded, ifs);
        string_destroy(&expanded);
    }
}

/**
 * Expand the parts of a word into fields. Returns the fields; *out_glob (if
 * given) receives a per-field array (owned by the caller, freed with xfree)
 * telling which fields are candidates for pathname expansion.
 */
static strlist_t *expand_parts_to_fields(miga_frame_t *frame, const part_list_t *parts,
                                         bool **out_glob, strlist_t **out_patterns)
{
    field_builder_t fb;
    fb_init(&fb);
    string_t *ifs = get_ifs(frame);

    fb_append_parts(frame, &fb, parts, ifs, false);

    if (fb.has_content)
        fb_push_current(&fb);
    /* fb_push_current() leaves fresh empty strings behind */
    string_destroy(&fb.current);
    string_destroy(&fb.current_pattern);

    string_destroy(&ifs);
    if (out_glob)
        *out_glob = fb.glob;
    else
        xfree(fb.glob);
    if (out_patterns)
        *out_patterns = fb.patterns;
    else
        strlist_destroy(&fb.patterns);
    return fb.fields;
}

/**
 * Remove quote characters from a string (final step of word expansion).
 * Note: This is typically handled during tokenization/parsing, but included
 * for completeness in the expansion sequence.
 */
static string_t *remove_quotes(const string_t *text)
{
    /* In our implementation, quotes are already removed during tokenization.
     * Parts track was_single_quoted and was_double_quoted flags.
     * This function is a no-op but kept for API completeness. */
    return string_create_from(text);
}

/* ============================================================================
 * High-Level Expansion Functions
 * ============================================================================ */

/**
 * Expands a single WORD token into a list of strings, applying all relevant expansions.
 * This may have side effects from parameter expansions with modifiers and command substitutions.
 */
strlist_t *exec_frame_expander_expand_word(miga_frame_t *frame, const token_t *tok)
{
    if (!tok || tok->type != TOKEN_WORD)
    {
        return NULL;
    }

    part_list_t *tilded = tilde_expand_parts(frame, token_get_parts_const(tok), false);

    /* Check if any expansion is needed */
    if (!tilded && !tok->needs_expansion && !tok->needs_field_splitting &&
        !tok->needs_pathname_expansion)
    {
        /* No expansion: return literal text */
        string_t *text = token_get_all_text(tok);
        strlist_t *result = strlist_create();
        strlist_move_push_back(result, &text);
        return result;
    }

    /* Expand the parts into fields: unquoted expansion results are field-split
     * as they are appended, "$@" yields one field per parameter. */
    bool *glob_flags = NULL;
    strlist_t *patterns = NULL;
    strlist_t *fields = expand_parts_to_fields(frame, tilded ? tilded : token_get_parts_const(tok),
                                               &glob_flags, &patterns);
    if (tilded)
        part_list_destroy(&tilded);

    /* Pathname expansion of the fields that hold unquoted pattern characters
     * (unless set -f). A pattern that matches nothing stays as it is. */
    bool noglob = frame && frame->opt_flags && frame->opt_flags->noglob;
    if (!noglob && glob_flags)
    {
        strlist_t *globs = strlist_create();
        for (int i = 0; i < strlist_size(fields); i++)
        {
            const string_t *field = strlist_at(fields, i);
            if (!glob_flags[i])
            {
                strlist_push_back(globs, field);
                continue;
            }
            /* Match with the pattern, in which quoted pattern characters
             * are escaped; with no match the field stays as written. */
            strlist_t *matches = glob_util_expand_path(strlist_at(patterns, i));
            if (!matches)
            {
                strlist_push_back(globs, field);
                continue;
            }
            for (int j = 0; j < strlist_size(matches); j++)
                strlist_push_back(globs, strlist_at(matches, j));
            strlist_destroy(&matches);
        }
        strlist_destroy(&fields);
        fields = globs;
    }
    xfree(glob_flags);
    if (patterns)
        strlist_destroy(&patterns);

    return fields;
}

string_t *expand_word_nosplit(miga_frame_t *frame, const token_t *tok)
{
    if (!tok || tok->type != TOKEN_WORD)
    {
        return NULL;
    }

    part_list_t *tilded = tilde_expand_parts(frame, token_get_parts_const(tok), false);

    /* If no expansion is needed at all, return the literal text */
    if (!tilded && !tok->needs_expansion)
    {
        return token_get_all_text(tok);
    }

    /* Expand parts (tilde, parameter, command subst, arithmetic)
     * but skip field splitting and pathname expansion */
    string_t *result =
        expand_parts_to_string(frame, tilded ? tilded : token_get_parts_const(tok));
    if (tilded)
        part_list_destroy(&tilded);
    return result;
}

/* Append text to a pattern with the pattern characters escaped, so that
 * fnmatch() matches them literally. */
static void append_pattern_literal(string_t *pattern, const string_t *text)
{
    for (int i = 0; i < string_length(text); i++)
    {
        char c = string_at(text, i);
        if (c == '*' || c == '?' || c == '[' || c == '\\')
            string_append_char(pattern, '\\');
        string_append_char(pattern, c);
    }
}

/* Build an fnmatch() pattern from expanded parts: quoted text is matched
 * literally, unquoted text keeps its pattern characters. */
static string_t *expand_parts_to_pattern(miga_frame_t *frame, const part_list_t *parts)
{
    string_t *result = string_create();
    for (int i = 0; i < part_list_size(parts); i++)
    {
        const part_t *part = part_list_get(parts, i);
        bool quoted = part->was_single_quoted || part->was_double_quoted;

        string_t *text;
        if (part->was_single_quoted && part->type == PART_LITERAL)
            text = string_create_from(part->text);
        else
            text = expand_part(frame, part);
        if (!text)
            continue;
        if (quoted)
            append_pattern_literal(result, text);
        else
            string_append(result, text);
        string_destroy(&text);
    }
    return result;
}

string_t *expand_word_pattern(miga_frame_t *frame, const token_t *tok)
{
    if (!tok || tok->type != TOKEN_WORD)
        return NULL;

    part_list_t *tilded = tilde_expand_parts(frame, token_get_parts_const(tok), false);
    string_t *result =
        expand_parts_to_pattern(frame, tilded ? tilded : token_get_parts_const(tok));
    if (tilded)
        part_list_destroy(&tilded);
    return result;
}

/**
 * Expand a list of WORD tokens into a list of strings, applying all relevant expansions.
 * This may have side effects from parameter expansions with modifiers and command substitutions.
 */
strlist_t *expand_words(miga_frame_t *frame, const token_list_t *tokens)
{
    if (!tokens)
    {
        return NULL;
    }

    strlist_t *result = strlist_create();

    for (int i = 0; i < token_list_size(tokens); i++)
    {
        const token_t *tok = token_list_get(tokens, i);
        strlist_t *expanded = exec_frame_expander_expand_word(frame, tok);

        if (expanded)
        {
            for (int j = 0; j < strlist_size(expanded); j++)
            {
                strlist_push_back(result, strlist_at(expanded, j));
            }
            strlist_destroy(&expanded);
        }
    }

    return result;
}

string_t *expand_string(miga_frame_t *frame, const string_t *text, expand_flags_t flags)
{
    /* TODO: Implement proper string expansion with flags */
    /* For now, just return a copy if no expansion requested */
    (void)frame;
    (void)flags;
    return string_create_from(text);
}

string_t *expand_redirection_target(miga_frame_t *frame, const token_t *tok)
{
    if (!tok || tok->type != TOKEN_WORD)
    {
        return NULL;
    }

    /* Redirection targets: tilde, parameter, command, arithmetic expansion
     * but NO field splitting or pathname expansion. On an expansion error
     * (set -u, ${x?}, bad arithmetic) return NULL: the redirection fails and
     * the error stays pending for the command to report. */
    string_t *result = expand_parts_to_string(frame, token_get_parts_const(tok));
    if (frame->executor && frame->executor->expansion_error)
        string_destroy(&result);
    return result;
}

string_t *expand_assignment_value(miga_frame_t *frame, const token_t *tok)
{
    Expects_not_null(frame);
    Expects_not_null(tok);
    Expects_eq(tok->type, TOKEN_ASSIGNMENT_WORD);

    /* Assignment values: tilde, parameter, command, arithmetic expansion
     * but NO field splitting or pathname expansion */
    part_list_t *tilded = tilde_expand_parts(frame, tok->assignment_value, true);
    string_t *result = expand_parts_to_string(frame, tilded ? tilded : tok->assignment_value);
    if (tilded)
        part_list_destroy(&tilded);
    return result;
}

string_t *expand_heredoc(miga_frame_t *frame, const string_t *body, bool is_quoted)
{
    if (is_quoted)
    {
        /* Quoted delimiter: the body is literal */
        return string_create_from(body);
    }
    return expand_text_as_dquoted(frame, body, true);
}

/**
 * Expand raw text as the contents of a double-quoted string (used for
 * unquoted here-document bodies and for ${var-word} words inside double
 * quotes).
 */
static string_t *expand_text_as_dquoted(miga_frame_t *frame, const string_t *body,
                                        bool is_heredoc)
{

    /* POSIX 2.7.4: with an unquoted delimiter the body undergoes parameter
     * expansion, command substitution and arithmetic expansion, and backslash
     * quotes only $ ` \ and newline: exactly the rules for the contents of a
     * double-quoted string, except that the double-quote character itself is
     * ordinary. So wrap the body in double quotes, escaping every literal
     * double quote (a backslash before one must be kept as a backslash), lex
     * it as one word, and expand the word's parts with no field splitting.
     * Quotes inside $(...), $((...)) and `...` are part of that command or
     * expression and are left alone. */
    const char *text = string_cstr(body);
    int len = string_length(body);
    string_t *quoted = string_create();
    string_append_char(quoted, '"');
    int paren_depth = 0;   /* inside $( ... ) or $(( ... )) */
    bool in_backquote = false;
    for (int i = 0; i < len; i++)
    {
        char c = text[i];
        if (c == '\\' && i + 1 < len)
        {
            /* Copy the pair unchanged, except that \" must stay a literal
             * backslash followed by a literal quote. */
            char next = text[i + 1];
            if (next == '"' && is_heredoc && paren_depth == 0 && !in_backquote)
                string_append_cstr(quoted, "\\\\\\\"");
            else
            {
                string_append_char(quoted, c);
                string_append_char(quoted, next);
            }
            i++;
            continue;
        }
        if (!in_backquote && c == '$' && i + 1 < len && text[i + 1] == '(')
        {
            paren_depth++;
            string_append_char(quoted, c);
            string_append_char(quoted, '(');
            i++;
            continue;
        }
        if (paren_depth > 0)
        {
            /* Quoted text inside the command (a ")" in "a)b" or 'a)b') does
             * not end it: copy it through to the closing quote */
            if (c == '\'' || c == '"')
            {
                string_append_char(quoted, c);
                int j = i + 1;
                while (j < len && text[j] != c)
                {
                    if (c == '"' && text[j] == '\\' && j + 1 < len)
                        string_append_char(quoted, text[j++]);
                    string_append_char(quoted, text[j++]);
                }
                if (j < len)
                    string_append_char(quoted, text[j]);
                i = j;
                continue;
            }
            if (c == '(')
                paren_depth++;
            else if (c == ')')
                paren_depth--;
            string_append_char(quoted, c);
            continue;
        }
        if (c == '`')
        {
            in_backquote = !in_backquote;
            string_append_char(quoted, c);
            continue;
        }
        if (c == '"' && !in_backquote)
        {
            string_append_cstr(quoted, "\\\"");
            continue;
        }
        string_append_char(quoted, c);
    }
    string_append_char(quoted, '"');

    token_list_t *tokens = token_list_create();
    lex_status_t st = lex_cstr_to_tokens(string_cstr(quoted), tokens);
    string_destroy(&quoted);

    string_t *result = NULL;
    if (st == LEX_OK && token_list_size(tokens) >= 1 &&
        token_get_type(token_list_get(tokens, 0)) == TOKEN_WORD)
    {
        result = expand_parts_to_string(frame, token_get_parts_const(token_list_get(tokens, 0)));
    }
    token_list_destroy(&tokens);

    if (!result && is_heredoc)
    {
        /* An unterminated ${, $( or ` in the body: an expansion error that
         * fails the command, as in bash ("bad substitution") */
        exec_set_error_printf(frame->executor, "here-document: bad substitution");
        return NULL;
    }
    if (!result)
    {
        log_warn("expand_text_as_dquoted: could not lex the text; using it unexpanded");
        result = string_create_from(body);
    }
    return result;
}

/* ============================================================================
 * Legacy/Compatibility Functions
 * ============================================================================ */

strlist_t *exec_expand_word(miga_exec_t *executor, const token_t *tok)
{
    if (!executor)
        return NULL;
    return exec_frame_expander_expand_word(executor->current_frame, tok);
}

strlist_t *exec_expand_words(miga_exec_t *executor, const token_list_t *tokens)
{
    if (!executor)
        return NULL;
    return expand_words(executor->current_frame, tokens);
}

string_t *exec_expand_redirection_target(miga_exec_t *executor, const token_t *tok)
{
    if (!executor)
        return NULL;
    return expand_redirection_target(executor->current_frame, tok);
}

string_t *exec_expand_assignment_value(miga_exec_t *executor, const token_t *tok)
{
    if (!executor)
        return NULL;
    return expand_assignment_value(executor->current_frame, tok);
}

string_t *exec_expand_heredoc(miga_exec_t *executor, const string_t *body, bool is_quoted)
{
    if (!executor)
        return NULL;
    return expand_heredoc(executor->current_frame, body, is_quoted);
}

string_t *exec_expand_tilde(miga_exec_t *executor, const string_t *text)
{
    miga_frame_t *frame = executor ? executor->current_frame : NULL;
    return expand_tilde(frame, text);
}

/* ============================================================================
 * Callback for External Use
 * ============================================================================ */

string_t *exec_command_subst_callback(void *userdata, const string_t *command)
{
    miga_exec_t *executor = (miga_exec_t *)userdata;
    miga_frame_t *frame = executor ? executor->current_frame : NULL;
    return expand_command_subst(frame, command);
}
