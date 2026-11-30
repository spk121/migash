/**
 * @file lexer_heredoc.c
 * @brief Lexer module for POSIX shell heredoc body processing
 *
 * This module handles the lexing of heredoc bodies according to POSIX
 * specification. Heredocs have unique processing rules that differ from
 * normal shell input.
 *
 * Per POSIX:
 * - If any part of the delimiter word is quoted, the heredoc body is literal
 * - Otherwise, the body undergoes expansion similar to double-quoted strings
 * - Backslash-newline sequences are removed during delimiter search
 * - For <<-, leading tabs (not spaces) are stripped from each line
 * - Within unquoted heredoc, backslash escapes: $ ` \ newline
 * - Double quotes are literal except within $(), ``, or ${}
 */
#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include <ctype.h>
#include <string.h>

#define LEXER_INTERNAL
#include "lexer_heredoc.h"

#include "lexer.h"
#include "token.h"
static bool lexer_check_heredoc_delimiter(lexer_t *lx, const string_t *delim, bool strip_tabs);

#if 0
/**
 * Check if a character is a special parameter character.
 * These can follow $ directly without braces.
 * NOTE: Currently unused but kept for future expansion handling in heredocs.
 */
static bool is_special_param_char(char c) __attribute__((unused));
static bool is_special_param_char(char c)
{
    return (isdigit(c) || c == '#' || c == '?' || c == '-' || c == '$' || c == '!' || c == '@' ||
            c == '*' || c == '_');
}

/**
 * Check if a character can start a parameter name.
 * NOTE: Currently unused but kept for future expansion handling in heredocs.
 */
static bool is_name_start_char(char c) __attribute__((unused));
static bool is_name_start_char(char c)
{
    return (isalpha(c) || c == '_');
}
#endif

/**
 * Characters that can be escaped with backslash in unquoted heredoc.
 * Per POSIX, backslash in heredoc behaves like inside double quotes.
 */
static bool lexer_check_heredoc_delimiter(lexer_t *lx, const string_t *delim, bool strip_tabs)
{
    Expects_not_null(lx);
    Expects_not_null(delim);

    int pos = lx->pos;
    int pos_initial = pos;

    if (strip_tabs)
    {
        int after_tabs = string_find_first_not_of_cstr_at(lx->input, "\t", pos);
        if (after_tabs != -1)
            pos = after_tabs;
    }

    if (string_compare_substring(lx->input, pos, pos + string_length(delim), delim, 0,
                                 string_length(delim)) != 0)
        return false;

    pos += string_length(delim);

    // Must be followed by newline or EOF
    Expects_le(pos, string_length(lx->input));
    if (string_length(lx->input) == pos)
    {
        // Delimiter is the last line of the input with no trailing newline:
        // the here-document is complete.
        lexer_advance_n_chars(lx, pos - pos_initial);
        return true;
    }
    else if (string_at(lx->input, pos) == '\n')
    {
        lexer_advance_n_chars(lx, pos - pos_initial + 1); // consume delimiter and newline
        return true;
    }

    return false;
}

/* True when the body read so far (DONE followed by MORE) ends with a newline
 * escaped by a backslash: with an unquoted delimiter that joins the next line
 * to it, so the next line is not a line of its own and cannot be the
 * delimiter (POSIX 2.7.4, as in dash and bash). */
static bool heredoc_ends_in_continuation(const string_t *done, const string_t *more)
{
    int n_more = string_length(more);
    int n_done = done ? string_length(done) : 0;
    int total = n_done + n_more;
    if (total == 0)
        return false;
#define HD_AT(k) ((k) >= n_done ? string_at(more, (k) - n_done) : string_at(done, (k)))
    if (HD_AT(total - 1) != '\n')
        return false;
    int backslashes = 0;
    for (int k = total - 2; k >= 0 && HD_AT(k) == '\\'; k--)
        backslashes++;
#undef HD_AT
    return (backslashes % 2) == 1;
}

lex_status_t lexer_process_heredoc_body(lexer_t *lx)
{
    Expects_not_null(lx);
    if (lx->heredoc_index >= lx->heredoc_queue.size)
        return LEX_OK;

    heredoc_entry_t *entry = &lx->heredoc_queue.entries[lx->heredoc_index];
    const string_t *delim = entry->delimiter;
    bool strip_tabs = entry->strip_tabs;
    bool quoted = entry->delimiter_quoted;

    /* Create or continue building the heredoc content string.
     * We store it temporarily on current_token->heredoc_content,
     * but we won't emit the current_token as a WORD - we'll transfer
     * the content to the TOKEN_END_OF_HEREDOC when we find the delimiter. */
    if (lx->current_token == NULL)
    {
        log_debug("lexer_process_heredoc_body: creating temporary token for heredoc content");
        lx->current_token = token_create_word();
        lx->current_token->heredoc_content = string_create();
    }
    string_t *content = string_create();

    while (!lexer_at_end(lx))
    {
        /* Only a whole line can be the delimiter; with an unquoted delimiter
         * a line continued by backslash-newline goes on into the next one */
        bool at_line_start = lx->pos == 0 || string_at(lx->input, lx->pos - 1) == '\n';
        if (at_line_start && !quoted &&
            heredoc_ends_in_continuation(lx->current_token->heredoc_content, content))
            at_line_start = false;

        /* Skip leading tabs if <<- */
        if (strip_tabs && at_line_start)
        {
            while (lexer_peek(lx) == '\t')
                lexer_advance(lx);
        }

        /* Check for delimiter line */
        if (at_line_start && lexer_check_heredoc_delimiter(lx, delim, strip_tabs))
        {
            /* Found delimiter — finish this heredoc */
            string_append(lx->current_token->heredoc_content, content);
            string_destroy(&content);

            /* Create TOKEN_END_OF_HEREDOC with all heredoc info */
            token_t *end_tok = token_create(TOKEN_END_OF_HEREDOC);
            end_tok->heredoc_delimiter = string_create_from(delim);
            end_tok->heredoc_content = lx->current_token->heredoc_content;
            end_tok->heredoc_delim_quoted = quoted;
            end_tok->needs_expansion = !quoted;

            /* Clear the temporary token's heredoc_content so it doesn't get freed twice */
            lx->current_token->heredoc_content = NULL;

            /* Destroy the temporary token (we don't emit it) */
            token_destroy(&lx->current_token);
            lx->current_token = NULL;
            lx->in_word = false;

            /* Emit the TOKEN_END_OF_HEREDOC */
            token_list_append(lx->tokens, end_tok);

            lx->heredoc_index++;
            if (lx->heredoc_index >= lx->heredoc_queue.size)
            {
                lx->reading_heredoc = false;
                lexer_empty_heredoc_queue(lx);
                lexer_pop_mode(lx);
            }
            return LEX_OK;
        }

        /* Not delimiter — read the line */
        char c = lexer_peek(lx);

        if (c == '\n')
        {
            string_append_char(content, '\n');
            lexer_advance(lx);
            lx->line_no++;
            lx->col_no = 1;
            continue;
        }

        /* The body is kept exactly as written. For an unquoted delimiter the
         * backslash rules (\$ \` \\ and backslash-newline) are applied by
         * expand_heredoc() together with the expansions, like the contents of
         * a double-quoted string (POSIX 2.7.4); a quoted delimiter means the
         * body is literal. Applying the escapes here as well would process
         * them twice. */
        /* All other characters (including $ and `) are kept for later expansion */
        string_append_char(content, c);
        lexer_advance(lx);
    }

    /* End of input without finding delimiter - need more input */
    string_append(lx->current_token->heredoc_content, content);
    string_destroy(&content);
    return LEX_INCOMPLETE;
}

const string_t *lexer_pending_heredoc_delimiter(const lexer_t *lx, bool *needs_newline)
{
    Expects_not_null(lx);
    Expects_not_null(needs_newline);
    *needs_newline = false;
    if (!lx->reading_heredoc || lx->heredoc_index >= lx->heredoc_queue.size)
        return NULL;
    const heredoc_entry_t *entry = &lx->heredoc_queue.entries[lx->heredoc_index];
    const string_t *content = lx->current_token ? lx->current_token->heredoc_content : NULL;
    if (content && string_length(content) > 0)
    {
        /* The delimiter must be a line of its own: not glued to a last line
         * without a newline, nor joined to one continued by backslash */
        *needs_newline = string_at(content, string_length(content) - 1) != '\n' ||
                         (!entry->delimiter_quoted && heredoc_ends_in_continuation(NULL, content));
    }
    return entry->delimiter;
}
