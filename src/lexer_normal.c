#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include <ctype.h>
#include <limits.h>

#define LEXER_INTERNAL
#include "lexer_normal.h"

#include "lexer.h"
#include "token.h"

// Operators that can appear in normal mode
static const char normal_mode_operators[TOKEN_TYPE_COUNT][4] = {
    [TOKEN_DLESSDASH] = "<<-", [TOKEN_AND_IF] = "&&",   [TOKEN_OR_IF] = "||",
    [TOKEN_DSEMI] = ";;",      [TOKEN_DLESS] = "<<",    [TOKEN_DGREAT] = ">>",
    [TOKEN_LESSAND] = "<&",    [TOKEN_GREATAND] = ">&", [TOKEN_LESSGREAT] = "<>",
    [TOKEN_CLOBBER] = ">|",    [TOKEN_PIPE] = "|",      [TOKEN_SEMI] = ";",
    [TOKEN_SEMIAND] = ";&",    [TOKEN_AMPER] = "&",       [TOKEN_LPAREN] = "(",    [TOKEN_RPAREN] = ")",
    [TOKEN_GREATER] = ">",     [TOKEN_LESS] = "<",
};

static bool try_emit_io_number(lexer_t *lx);
static bool try_emit_braced_io_location(lexer_t *lx);

static bool is_delimiter_char(char c)
{
    return (c == ' ' || c == '\t' || c == '\n' || c == ';' || c == '&' || c == '|' || c == '<' ||
            c == '>' || c == '(' || c == ')');
}

static bool is_special_param_char(char c)
{
    return (isdigit(c) || c == '#' || c == '?' || c == '-' || c == '$' || c == '!' || c == '@' ||
            c == '*' || c == '_');
}

static bool is_word_char(char c)
{
    return !(is_delimiter_char(c) || c == '\0');
}

static bool check_operator_at_position(const lexer_t *lx, const char *op)
{
    Expects_not_null(lx);
    Expects_not_null(op);
    Expects_lt(strlen(op), INT_MAX);
    Expects_not_null(lx->input);

    int len = (int) strlen(op);
    if (lx->pos + len > string_length(lx->input))
        return false;
    const char *input_data = string_data(lx->input);
    return (strncmp(&input_data[lx->pos], op, len) == 0);
}

static token_type_t match_operator(const lexer_t *lx)
{
    Expects_not_null(lx);

    for (int tlen = 3; tlen >= 1; tlen--)
    {
        for (int i = 0; i < TOKEN_TYPE_COUNT; i++)
        {
            const char *op = normal_mode_operators[i];
            if (strlen(op) != tlen)
                continue; // skip operators of different length

            if (check_operator_at_position(lx, op))
            {
                return (token_type_t)i;
            }
        }
    }
    return TOKEN_EOF; // no match
}

static void advance_over_operator(lexer_t *lx, token_type_t type)
{
    Expects_not_null(lx);

    int len = (int) strlen(normal_mode_operators[(int)type]);
    for (int i = 0; i < len; i++)
    {
        lexer_advance(lx);
    }
}

/* Parse a heredoc delimiter according to POSIX 2.3 rule 3.
 * Quotes are only allowed to surround the ENTIRE delimiter.
 * Returns true on success, false on syntax error.
 * Sets *out_delimiter_quoted if the delimiter was fully quoted or escaped.
 */
static bool get_heredoc_delimiter(lexer_t *lx, string_t *out_delimiter, bool *out_delimiter_quoted)
{
    Expects_not_null(lx);
    Expects_not_null(out_delimiter);
    Expects_not_null(out_delimiter_quoted);

    *out_delimiter_quoted = false;
    string_clear(out_delimiter);

    // Skip leading whitespace
    lexer_skip_whitespace(lx);

    if (lexer_at_end(lx) || lexer_peek(lx) == '\n')
    {
        lexer_set_error(lx, "heredoc delimiter cannot be empty");
        return false;
    }

    /* POSIX 2.7.4: the delimiter is the here_end word after quote removal; if
     * ANY part of the word is quoted ('EOF', "EOF", EO"F", \EOF) the body is
     * taken literally. So walk the word applying quote removal, remembering
     * whether any quoting was seen. The word ends at blank, newline or an
     * operator character. */
    while (!lexer_at_end(lx))
    {
        char c = lexer_peek(lx);

        if (c == '\'')
        {
            *out_delimiter_quoted = true;
            lexer_advance(lx); // opening '
            for (;;)
            {
                if (lexer_at_end(lx) || lexer_peek(lx) == '\n')
                {
                    lexer_set_error(lx, "unterminated single-quoted heredoc delimiter");
                    return false;
                }
                char q = lexer_advance(lx);
                if (q == '\'')
                    break;
                string_append_char(out_delimiter, q);
            }
            continue;
        }

        if (c == '"')
        {
            *out_delimiter_quoted = true;
            lexer_advance(lx); // opening "
            for (;;)
            {
                if (lexer_at_end(lx) || lexer_peek(lx) == '\n')
                {
                    lexer_set_error(lx, "unterminated double-quoted heredoc delimiter");
                    return false;
                }
                char q = lexer_advance(lx);
                if (q == '"')
                    break;
                if (q == '\\' && !lexer_at_end(lx))
                {
                    char next = lexer_peek(lx);
                    if (next == '\n')
                    {
                        lexer_advance(lx); // backslash-newline is removed
                        continue;
                    }
                    if (next == '"' || next == '\\' || next == '$' || next == '`')
                    {
                        string_append_char(out_delimiter, lexer_advance(lx));
                        continue;
                    }
                }
                string_append_char(out_delimiter, q);
            }
            continue;
        }

        if (c == '\\')
        {
            char next = lexer_peek_ahead(lx, 1);
            if (next == '\n')
            {
                lexer_advance(lx); // backslash-newline is removed
                lexer_advance(lx);
                continue;
            }
            if (next != '\0')
            {
                *out_delimiter_quoted = true;
                lexer_advance(lx); // skip the backslash
                string_append_char(out_delimiter, lexer_advance(lx));
                continue;
            }
        }

        if (c == ' ' || c == '\t' || c == '\n' || lexer_is_metachar(c) || c == '&' || c == ';')
            break; // delimiter ends here

        string_append_char(out_delimiter, c);
        lexer_advance(lx);
    }

    if (string_length(out_delimiter) == 0)
    {
        lexer_set_error(lx, "heredoc delimiter cannot be empty");
        return false;
    }

    lexer_skip_whitespace(lx);
    return true;
}

typedef enum
{
    HEREDOC_PROCESS_RESULT_NOT_HEREDOC,
    HEREDOC_PROCESS_RESULT_SUCCESS,
    HEREDOC_PROCESS_RESULT_ERROR,
    HEREDOC_PROCESS_RESULT_INCOMPLETE
} heredoc_process_result_t;

/* True when the here-document delimiter word that starts at POS (after the
 * operator) runs into a backslash-newline at the very end of the input, as in
 * "cat <<E\<newline>": the word goes on in the next line of input, which a
 * shell reading a line at a time has not got yet. */
static bool heredoc_delimiter_continues(const lexer_t *lx, int pos)
{
    const string_t *in = lx->input;
    int len = string_length(in);
    int i = pos;
    while (i < len && (string_at(in, i) == ' ' || string_at(in, i) == '\t'))
        i++;
    while (i < len)
    {
        char c = string_at(in, i);
        if (c == '\\')
        {
            if (i + 1 < len && string_at(in, i + 1) == '\n' && i + 2 >= len)
                return true;
            i += 2;
            continue;
        }
        if (c == ' ' || c == '\t' || c == '\n' || lexer_is_metachar(c) || c == '&' || c == ';')
            return false;
        i++;
    }
    return false;
}

static heredoc_process_result_t try_process_heredoc(lexer_t *lx)
{
    Expects_not_null(lx);
    Expects_not_null(lx->tokens);

    if (lexer_input_starts_with_integer(lx) && !lx->in_word)
    {
        int digit_count = 0;
        int io_number = lexer_peek_integer(lx, &digit_count);

        // Must be immediately followed by < or >
        char after = lexer_peek_ahead(lx, digit_count);
        if (after == '<' || after == '>')
        {
            // Emit IO_NUMBER only if it's part of a redirection
            // We'll let the operator matching below handle the redirection
            lexer_emit_io_number_token(lx, io_number);
            lexer_advance_n_chars(lx, digit_count);
        }
        // If not followed by < or >, it's just a regular word → fall through
    }

    /* Now check for the heredoc operator itself (simple case or after the consumed digits) */
    if (!lexer_input_starts_with(lx, "<<"))
        return HEREDOC_PROCESS_RESULT_NOT_HEREDOC;

    /* The whole delimiter word is needed before anything is consumed */
    if (heredoc_delimiter_continues(lx, lx->pos + (lexer_peek_ahead(lx, 2) == '-' ? 3 : 2)))
        return HEREDOC_PROCESS_RESULT_INCOMPLETE;

    /* A word just before the operator ("cat<<EOF") ends there */
    if (lx->in_word)
        lexer_finalize_word(lx);

    lexer_advance_n_chars(lx, 2); // consume <<

    bool strip_tabs = false;
    if (lexer_peek(lx) == '-')
    {
        lexer_advance(lx);
        strip_tabs = true;
        lexer_emit_token(lx, TOKEN_DLESSDASH);
    }
    else
    {
        lexer_emit_token(lx, TOKEN_DLESS);
    }

    /* Skip whitespace before delimiter */
    lexer_skip_whitespace(lx);

    /* Parse the delimiter word */
    string_t *delimiter = string_create();
    bool delimiter_quoted = false;

    if (!get_heredoc_delimiter(lx, delimiter, &delimiter_quoted))
    {
        string_destroy(&delimiter);
        return HEREDOC_PROCESS_RESULT_ERROR;
    }

    // Emit a word token for the delimiter
    lexer_start_word(lx);
    // FIXME: this may attempt to promote, which is incorrect.
    lexer_append_literal_cstr_to_word(lx, string_cstr(delimiter));
    lexer_finalize_word(lx);

    lexer_queue_heredoc(lx, delimiter, strip_tabs, delimiter_quoted);
    string_destroy(&delimiter);
    return HEREDOC_PROCESS_RESULT_SUCCESS;
}

lex_status_t lexer_process_one_normal_token(lexer_t *lx)
{
    Expects_not_null(lx);

    while (!lexer_at_end(lx))
    {
        char c = lexer_peek(lx);
        char c2 = lexer_peek_ahead(lx, 1);

        // Backslash-newline splicing (line continuation)
        if (c == '\\' && c2 == '\n')
        {
            lexer_advance(lx); // consume backslash
            lexer_advance(lx); // consume newline
            // After line continuation, check if we're at EOF
            // If so, we need more input
            if (lexer_at_end(lx))
            {
                return LEX_INCOMPLETE;
            }
            continue;
        }

        // Whitespace
        if (c == ' ' || c == '\t')
        {
            if (lx->in_word)
            {
                // End current word
                lexer_finalize_word(lx);
            }
            lexer_skip_whitespace(lx);
            continue;
        }

        // Newline
        if (c == '\n')
        {
            if (lx->in_word)
            {
                // End current word
                lexer_finalize_word(lx);
            }
            lexer_advance(lx);
            lexer_emit_token(lx, TOKEN_NEWLINE);

            // After a newline, if there are pending heredocs, enter heredoc body mode
            if (lx->heredoc_queue.size > 0 && !lx->reading_heredoc)
            {
                lx->reading_heredoc = true;
                lx->heredoc_index = 0;
                lexer_push_mode(lx, LEX_HEREDOC_BODY);
                return LEX_INCOMPLETE;
            }
            continue;
        }

        // IO_NUMBER detection
        if (try_emit_io_number(lx))
        {
            continue;
        }

        // Braced IO location detection
        if (try_emit_braced_io_location(lx))
        {
            continue;
        }

        // Heredoc detection
        heredoc_process_result_t result = try_process_heredoc(lx);
        if (result == HEREDOC_PROCESS_RESULT_SUCCESS)
            continue;
        else if (result == HEREDOC_PROCESS_RESULT_ERROR)
            return LEX_ERROR;
        else if (result == HEREDOC_PROCESS_RESULT_INCOMPLETE)
        {
            lx->need_more_input = true;
            return LEX_INCOMPLETE;
        }
        // else fall through

        // Normal operators
        token_type_t op;
        op = match_operator(lx);
        if (op)
        {
            if (lx->in_word)
                lexer_finalize_word(lx);
            advance_over_operator(lx, op);
            lexer_emit_token(lx, op);
            return LEX_OK;
        }

        if (c == '\\')
        {
            char next_c = lexer_peek_ahead(lx, 1);
            if (next_c == '\0')
            {
                return LEX_INCOMPLETE;
            }
            // Append escaped character to word
            if (!lx->in_word)
            {
                lexer_start_word(lx);
            }
            lexer_advance(lx);                                        // consume backslash
            lexer_append_escaped_char_to_word(lx, lexer_advance(lx)); // append next char
            token_set_quoted(lx->current_token, true);
            continue;
        }

        if (c == '`')
        {
            lexer_advance(lx);
            lexer_push_mode(lx, LEX_CMD_SUBST_BACKTICK);
            return LEX_INCOMPLETE;
        }

        if (c == '\'')
        {
            lexer_advance(lx); // skip opening quote
            lexer_note_quote_start(lx);
            lexer_push_mode(lx, LEX_SINGLE_QUOTE);
            return LEX_INCOMPLETE; // let single quote mode handle
        }

        if (c == '"')
        {
            lexer_advance(lx);
            lexer_note_quote_start(lx);
            lexer_push_mode(lx, LEX_DOUBLE_QUOTE);
            return LEX_INCOMPLETE;
        }
        if (c == '$')
        {
            c2 = lexer_peek_ahead(lx, 1);
            if (c2 == '\0')
            {
                return LEX_INCOMPLETE;
            }
            // Could be param, command, or arithmetic expansion
            else
            {
                char c3 = lexer_peek_ahead(lx, 2);
                if (c2 == '{')
                {
                    lexer_push_mode(lx, LEX_PARAM_EXP_BRACED);
                    lexer_advance(lx); // consume $
                    lexer_advance(lx); // consume {
                    return LEX_INCOMPLETE;
                }
                else if (c2 == '(' && c3 == '(')
                {
                    lexer_push_mode(lx, LEX_ARITH_EXP);
                    lexer_advance(lx); // consume $
                    lexer_advance(lx); // consume (
                    lexer_advance(lx); // consume (
                    return LEX_INCOMPLETE;
                }
                else if (c2 == '(')
                {
                    lexer_push_mode(lx, LEX_CMD_SUBST_PAREN);
                    lexer_advance(lx); // consume $
                    lexer_advance(lx); // consume (
                    return LEX_INCOMPLETE;
                }
                else if (is_word_char(c2) || is_special_param_char(c2))
                {
                    lexer_push_mode(lx, LEX_PARAM_EXP_UNBRACED);
                    lexer_advance(lx);
                    return LEX_INCOMPLETE;
                }
                else
                {
                    // Just a literal $
                    if (!lx->in_word)
                    {
                        lexer_start_word(lx);
                    }
                    lexer_append_literal_char_to_word(lx, lexer_advance(lx)); // append $
                    continue;
                }
            }
        }
        if (is_word_char(c) && c != '#')
        {
            if (!lx->in_word)
            {
                lexer_start_word(lx);
            }
            if (c == '=' && !lx->current_token->was_quoted)
            {
                lx->current_token->has_equals_before_quote = true;
            }
            lexer_append_literal_char_to_word(lx, lexer_advance(lx));
            continue;
        }
        else if (c == '#')
        {
            if (!lx->in_word)
            {
                // Comment - skip to end of line
                while (!lexer_at_end(lx) && lexer_peek(lx) != '\n')
                {
                    lexer_advance(lx);
                }
                continue;
            }
            // Inside a word '#' is an ordinary character (echo a#b)
            lexer_append_literal_char_to_word(lx, lexer_advance(lx));
            continue;
        }

        lexer_set_error(lx, "Unexpected character '%c'", c);
        return LEX_ERROR;
    }

    // End of input
    if (lx->in_word)
    {
        lexer_finalize_word(lx);
    }
    else if (lx->current_token != NULL)
    {
        lexer_set_error(lx, "Unexpected end of input");
        return LEX_ERROR;
    }
    lexer_emit_token(lx, TOKEN_EOF);
    return LEX_OK;
}

/*  IO_NUMBER detection */

static bool is_redirection_start_char(char c)
{
    return c == '<' || c == '>';
}

static bool try_emit_io_number(lexer_t *lx)
{
    Expects_not_null(lx);

    // 1. The digits must start a new token (e.g. "cmd 2>err", not "x=2>f").
    if (lx->in_word)
        return false;

    // 2. Must start with one or more digits
    if (!lexer_input_starts_with_integer(lx))
        return false;

    int digit_count = 0;
    int io_number = lexer_peek_integer(lx, &digit_count);
    if (digit_count == 0 || io_number < 0)
        return false;

    // 3. Must be IMMEDIATELY followed by a redirection operator char
    char next_char = lexer_peek_ahead(lx, digit_count);
    if (!is_redirection_start_char(next_char))
        return false;

    // Success! Emit IO_NUMBER and advance past digits
    lexer_emit_io_number_token(lx, io_number);
    lexer_advance_n_chars(lx, digit_count);

    // Do NOT advance over the redirection operator — let normal operator matching handle it
    return true;
}

static bool try_emit_braced_io_location(lexer_t *lx)
{
    Expects_not_null(lx);

    if (lexer_peek(lx) != '{')
        return false;

    char c = lexer_peek_ahead(lx, 1);
    if (!(isalnum((unsigned char)c) || c == '_'))
        return false;

    int n = 2; // already saw "{" and first identifier char
    while (true)
    {
        c = lexer_peek_ahead(lx, n);
        if (c == '\0' || c == '\n')
            return false;

        if (c == '}')
        {
            char next = lexer_peek_ahead(lx, n + 1);
            if (next == '<' || next == '>')
            {
                int len = n + 1; // include closing brace
                /* The inner text must be a decimal number or a valid name
                 * (POSIX.1-2024 token recognition). Anything else is an
                 * ordinary word, e.g. the command named "{2x}". */
                const char *inner = string_data(lx->input) + lx->pos + 1;
                int inner_len = len - 2;
                bool all_digits = true;
                for (int i = 0; i < inner_len; i++)
                    if (!isdigit((unsigned char)inner[i]))
                        all_digits = false;
                bool is_name = !isdigit((unsigned char)inner[0]);
                if (!all_digits && !is_name)
                    return false;

                string_t *io_location = string_create_from_cstr_len(inner, inner_len);
                lexer_emit_io_location_token(lx, string_cstr(io_location));
                string_destroy(&io_location);
                lexer_advance_n_chars(lx, len);
                return true;
            }
            // '}' not followed by redirection operator – not an IO location
            return false;
        }

        if (!(isalnum((unsigned char)c) || c == '_'))
            return false;
        n++;
    }
}
