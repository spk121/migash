#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include "tokenizer.h"

#include "lexer.h"
#include "logging.h"
#include "miga/string_t.h"
#include "token.h"
#include "miga/xalloc.h"
#include <ctype.h>
#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// Ignore warning 4061: enumerator in switch of enum is not explicitly handled by a case label
#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable : 4061)
#endif

/* ============================================================================
 * Constants
 * ============================================================================ */

static const int TOKENIZER_MAX_EXPANSION_DEPTH = 32;
static const int TOKENIZER_INITIAL_EXPANDED_ALIASES_CAPACITY = 8;

/* ============================================================================
 * Tokenizer Lifecycle Functions
 * ============================================================================ */

tokenizer_t *tokenizer_create(alias_store_t *aliases)
{
    tokenizer_t *tok = xcalloc(1, sizeof(tokenizer_t));

    tok->aliases = aliases; // does not take ownership
    tok->input_tokens = NULL;
    tok->input_pos = 0;
    tok->alias_next_pos = -1;
    tok->output_tokens = NULL;
    tok->buffered_tokens = token_list_create(); // Buffer for incomplete compound commands

    tok->expansion_depth = 0;
    tok->max_expansion_depth = TOKENIZER_MAX_EXPANSION_DEPTH;

    tok->expanded_aliases = xcalloc(TOKENIZER_INITIAL_EXPANDED_ALIASES_CAPACITY, sizeof(char *));
    tok->expanded_aliases_count = 0;
    tok->expanded_aliases_capacity = TOKENIZER_INITIAL_EXPANDED_ALIASES_CAPACITY;

    tok->error_msg = NULL;

    tok->at_command_position = true; // start at command position

    // Initialize compound command stack
    tok->compound_stack_capacity = 8; // Initial capacity
    tok->compound_stack = xcalloc(tok->compound_stack_capacity, sizeof(token_type_t));
    tok->compound_stack_size = 0;

    return tok;
}

void tokenizer_destroy(tokenizer_t **tok)
{
    Expects_not_null(tok);
    tokenizer_t *t = *tok;
    Expects_not_null(t);

    if (t->error_msg)
        string_destroy(&t->error_msg);

    // Free the buffered tokens
    if (t->buffered_tokens)
        token_list_destroy(&t->buffered_tokens);

    // Free the compound command stack
    if (t->compound_stack)
        xfree(t->compound_stack);

    // Free the expanded_aliases tracking array
    if (t->expanded_aliases)
    {
        for (int i = 0; i < t->expanded_aliases_count; i++)
        {
            xfree(t->expanded_aliases[i]);
        }
        xfree(t->expanded_aliases);
    }

    xfree(t);
    *tok = NULL;
}

void tokenizer_reset(tokenizer_t *tok)
{
    if (tok == NULL)
        return;

    // Clear compound command stack
    tok->compound_stack_size = 0;

    // Clear buffered tokens
    if (tok->buffered_tokens)
    {
        token_list_destroy(&tok->buffered_tokens);
        tok->buffered_tokens = token_list_create();
    }

    // Reset command position tracking
    tok->at_command_position = true;

    // Clear any error state
    tokenizer_clear_error(tok);

    // Note: We do NOT clear expanded_aliases or reset expansion_depth
    // because alias expansion state should persist across commands
}

/* ============================================================================
 * Error Handling Functions
 * ============================================================================ */

void tokenizer_set_error(tokenizer_t *tok, const char *format, ...)
{
    Expects_not_null(tok);
    Expects_not_null(format);

    if (tok->error_msg == NULL)
        tok->error_msg = string_create();

    va_list args;
    va_start(args, format);
    string_vprintf(tok->error_msg, format, args);
    va_end(args);
}

const char *tokenizer_get_error(const tokenizer_t *tok)
{
    if (tok == NULL || tok->error_msg == NULL)
        return NULL;
    return string_data(tok->error_msg);
}

void tokenizer_clear_error(tokenizer_t *tok)
{
    if (tok == NULL)
        return;
    if (tok->error_msg)
    {
        string_clear(tok->error_msg);
    }
}

/* ============================================================================
 * Recursion Tracking Functions
 * ============================================================================ */

void tokenizer_mark_alias_expanded(tokenizer_t *tok, const char *alias_name)
{
    Expects_not_null(tok);
    Expects_not_null(alias_name);

    // Check if we need to grow the array
    if (tok->expanded_aliases_count >= tok->expanded_aliases_capacity)
    {
        int new_capacity;
        // Check for overflow before doubling
        // We can safely double if capacity <= INT_MAX/2
        if (tok->expanded_aliases_capacity <= INT_MAX / 2)
        {
            new_capacity = tok->expanded_aliases_capacity * 2;
        }
        else
        {
            // Can't double, set to max or fail
            new_capacity = INT_MAX;
            if (tok->expanded_aliases_count >= new_capacity)
            {
                // Can't expand further
                return;
            }
        }

        tok->expanded_aliases = xrealloc(tok->expanded_aliases, new_capacity * sizeof(char *));
        tok->expanded_aliases_capacity = new_capacity;
    }

    // Add the alias name
    tok->expanded_aliases[tok->expanded_aliases_count] = xstrdup(alias_name);
    tok->expanded_aliases_count++;
}

bool tokenizer_is_alias_expanded(const tokenizer_t *tok, const char *alias_name)
{
    Expects_not_null(tok);
    Expects_not_null(alias_name);

    for (int i = 0; i < tok->expanded_aliases_count; i++)
    {
        if (strcmp(tok->expanded_aliases[i], alias_name) == 0)
        {
            return true;
        }
    }
    return false;
}

void tokenizer_clear_expanded_aliases(tokenizer_t *tok)
{
    Expects_not_null(tok);

    for (int i = 0; i < tok->expanded_aliases_count; i++)
    {
        xfree(tok->expanded_aliases[i]);
        tok->expanded_aliases[i] = NULL;
    }
    tok->expanded_aliases_count = 0;
}

/* ============================================================================
 * alias_t Expansion Helper Functions
 * ============================================================================ */

bool tokenizer_alias_ends_with_blank(const char *alias_value)
{
    if (alias_value == NULL || *alias_value == '\0')
        return false;

    // Find the last character
    size_t len = strlen(alias_value);
    char last = alias_value[len - 1];

    return (last == ' ' || last == '\t');
}

char *tokenizer_extract_word_text(const token_t *token)
{
    if (token == NULL || token_get_type(token) != TOKEN_WORD)
        return NULL;

    // Only handle simple literal words (no expansions)
    if (token_part_count(token) != 1)
        return NULL;

    part_t *part = token_get_part(token, 0);
    if (part_get_type(part) != PART_LITERAL)
        return NULL;

    const string_t *text = part_get_text(part);
    if (text == NULL)
        return NULL;

    return xstrdup(string_cstr(text));
}

/* ============================================================================
 * Compound Command Stack Functions
 * ============================================================================ */

/**
 * Push an opening token onto the compound command stack.
 */
static void tokenizer_push_compound(tokenizer_t *tok, token_type_t opening_token)
{
    Expects_not_null(tok);

    // Grow stack if needed
    if (tok->compound_stack_size >= tok->compound_stack_capacity)
    {
        int new_capacity = tok->compound_stack_capacity * 2;
        if (new_capacity < tok->compound_stack_capacity) // Overflow check
            new_capacity = INT_MAX;

        tok->compound_stack = xrealloc(tok->compound_stack, new_capacity * sizeof(token_type_t));
        tok->compound_stack_capacity = new_capacity;
    }

    tok->compound_stack[tok->compound_stack_size++] = opening_token;
}

/**
 * Get the expected closing token for an opening token.
 */
static token_type_t tokenizer_get_closing_token(token_type_t opening_token)
{
    switch (opening_token)
    {
    case TOKEN_IF:      return TOKEN_FI;
    case TOKEN_WHILE:   return TOKEN_DONE;
    case TOKEN_UNTIL:   return TOKEN_DONE;
    case TOKEN_FOR:     return TOKEN_DONE;
    case TOKEN_CASE:    return TOKEN_ESAC;
    case TOKEN_LBRACE:  return TOKEN_RBRACE;
    default:            return TOKEN_WORD; // Should never happen
    }
}

/**
 * Get a human-readable name for a token type.
 */
static const char *tokenizer_token_name(token_type_t type)
{
    switch (type)
    {
    case TOKEN_IF:      return "if";
    case TOKEN_THEN:    return "then";
    case TOKEN_ELIF:    return "elif";
    case TOKEN_ELSE:    return "else";
    case TOKEN_FI:      return "fi";
    case TOKEN_WHILE:   return "while";
    case TOKEN_UNTIL:   return "until";
    case TOKEN_FOR:     return "for";
    case TOKEN_DO:      return "do";
    case TOKEN_DONE:    return "done";
    case TOKEN_CASE:    return "case";
    case TOKEN_ESAC:    return "esac";
    case TOKEN_LBRACE:  return "{";
    case TOKEN_RBRACE:  return "}";
    default:            return "???";
    }
}

/**
 * Pop and validate a closing token against the compound command stack.
 * Returns true if valid, false if mismatch (sets error message).
 */
static bool tokenizer_pop_compound(tokenizer_t *tok, token_type_t closing_token)
{
    Expects_not_null(tok);

    // Check if stack is empty
    if (tok->compound_stack_size == 0)
    {
        tokenizer_set_error(tok, "Unexpected closing token '%s' with no matching opening token",
                          tokenizer_token_name(closing_token));
        return false;
    }

    // Get the expected closing token for what's on top of stack
    token_type_t opening_token = tok->compound_stack[tok->compound_stack_size - 1];
    token_type_t expected_closing = tokenizer_get_closing_token(opening_token);

    // Check if closing token matches
    if (closing_token != expected_closing)
    {
        tokenizer_set_error(tok, "Mismatched compound command: expected '%s' to close '%s', but got '%s'",
                          tokenizer_token_name(expected_closing),
                          tokenizer_token_name(opening_token),
                          tokenizer_token_name(closing_token));
        return false;
    }

    // Valid match - pop the stack
    tok->compound_stack_size--;
    return true;
}

/* ============================================================================
 * Context Management Functions
 * ============================================================================ */

void tokenizer_update_command_position(tokenizer_t *tok, const token_t *token)
{
    Expects_not_null(tok);
    Expects_not_null(token);

    token_type_t type = token_get_type(token);

    // After these tokens, the next word is at a command position
    switch (type)
    {
    case TOKEN_NEWLINE:
    case TOKEN_SEMI:
    case TOKEN_AMPER:
    case TOKEN_PIPE:
    case TOKEN_AND_IF:
    case TOKEN_OR_IF:
    case TOKEN_BANG:    /* ! { ... }, ! if ... */
    case TOKEN_LPAREN:
    case TOKEN_RPAREN:  /* After ) in function definition, { should be recognized */
    case TOKEN_DSEMI:
    case TOKEN_SEMIAND:
    case TOKEN_IF:
    case TOKEN_THEN:
    case TOKEN_ELSE:
    case TOKEN_ELIF:
    case TOKEN_DO:
    case TOKEN_WHILE:
    case TOKEN_UNTIL:
    case TOKEN_FOR:
    case TOKEN_CASE:
    case TOKEN_LBRACE:
    /* After the word that ends a compound command, a reserved word may
     * follow: the end of an enclosing one ({ { :; } }, then { :; } fi) */
    case TOKEN_RBRACE:
    case TOKEN_FI:
    case TOKEN_DONE:
    case TOKEN_ESAC:
        tok->at_command_position = true;
        tok->in_cmd_prefix = false;
        // Clear expanded aliases - we're starting a new command
        tokenizer_clear_expanded_aliases(tok);
        break;

    case TOKEN_ASSIGNMENT_WORD:
        // Still in the command prefix: the next word may be another
        // assignment or the command name, but not a reserved word.
        tok->at_command_position = true;
        tok->in_cmd_prefix = true;
        break;

    case TOKEN_END_OF_HEREDOC:
        /* Marks where a here-document body ended; it follows the newline
         * that ended the line, and the next line still starts a command */
        break;

    default:
        // After a word or other token, we're no longer at command position
        // (unless the alias ends with a blank, which is handled separately)
        tok->at_command_position = false;
        tok->in_cmd_prefix = false;
        break;
    }
}

/* ============================================================================
 * alias_t Expansion Functions
 * ============================================================================ */

bool tokenizer_is_alias_eligible(const tokenizer_t *tok, const token_t *token)
{
    if (tok == NULL || token == NULL)
        return false;

    // Only expand at command positions, or right after an alias whose value
    // ends in a blank
    if (!tok->at_command_position && tok->input_pos != tok->alias_next_pos)
        return false;

    // Only expand WORD tokens
    if (token_get_type(token) != TOKEN_WORD)
        return false;

    // Don't expand quoted words
    if (token_was_quoted(token))
        return false;

    // Don't expand if the token has complex parts (expansions)
    if (token_part_count(token) != 1)
        return false;

    part_t *part = token_get_part(token, 0);
    if (part_get_type(part) != PART_LITERAL)
        return false;

    // Don't expand if it was quoted at the part level
    if (part_was_single_quoted(part) || part_was_double_quoted(part))
        return false;

    return true;
}

tok_status_t tokenizer_relex_text(tokenizer_t *tok, const char *text)
{
    Expects_not_null(tok);
    Expects_not_null(text);

    // Create a lexer for the alias expansion text
    lexer_t *lx = lexer_create();
    lexer_append_input_cstr(lx, text);

    token_list_t *relexed_tokens = token_list_create();
    int num_tokens_read = 0;
    lex_status_t status = lexer_tokenize(lx, relexed_tokens, &num_tokens_read);

    if (status != LEX_OK)
    {
        tokenizer_set_error(tok, "Failed to re-lex alias expansion: %s", lexer_get_error(lx));
        token_list_destroy(&relexed_tokens);
        lexer_destroy(&lx);
        return TOK_ERROR;
    }

    // Insert the re-lexed tokens into our input stream at the current position
    int num_new_tokens = token_list_size(relexed_tokens);

    if (num_new_tokens > 0)
    {
        // Detach tokens from relexed_tokens list
        int detached_size;
        token_t **detached_tokens = token_list_release(relexed_tokens, &detached_size);

        // Insert them into input_tokens at current position
        int result = token_list_insert_range(tok->input_tokens, tok->input_pos,
                                              detached_tokens, detached_size);

        // Free the detached array (tokens are now owned by input_tokens)
        xfree(detached_tokens);

        if (result != 0)
        {
            tokenizer_set_error(tok, "Failed to insert re-lexed tokens");
            token_list_destroy(&relexed_tokens);
            lexer_destroy(&lx);
            return TOK_ERROR;
        }
    }

    token_list_destroy(&relexed_tokens);
    lexer_destroy(&lx);

    return TOK_OK;
}

tok_status_t tokenizer_expand_alias(tokenizer_t *tok, const char *alias_name)
{
    Expects_not_null(tok);
    Expects_not_null(alias_name);

    // Check expansion depth
    if (tok->expansion_depth >= tok->max_expansion_depth)
    {
        tokenizer_set_error(tok, "Maximum alias expansion depth exceeded");
        return TOK_ERROR;
    }

    // Look up the alias value
    const char *alias_value = alias_store_get_value_cstr(tok->aliases, alias_name);
    if (alias_value == NULL)
    {
        // No alias found - this shouldn't happen if called correctly
        return TOK_OK;
    }

    // Mark this alias as expanded
    tokenizer_mark_alias_expanded(tok, alias_name);
    tok->expansion_depth++;

    // Check if the alias ends with a blank
    bool check_next = tokenizer_alias_ends_with_blank(alias_value);

    // Re-lex the alias value
    int size_before = token_list_size(tok->input_tokens);
    tok_status_t status = tokenizer_relex_text(tok, alias_value);
    int inserted = token_list_size(tok->input_tokens) - size_before;

    tok->expansion_depth--;

    if (status != TOK_OK)
    {
        // On error, remove the alias from the expanded list to allow retry
        if (tok->expanded_aliases_count > 0)
        {
            // Remove the last added alias (which should be this one)
            xfree(tok->expanded_aliases[tok->expanded_aliases_count - 1]);
            tok->expanded_aliases[tok->expanded_aliases_count - 1] = NULL;
            tok->expanded_aliases_count--;
        }
        return status;
    }

    // If the alias ends with a blank, the word after the expansion is also
    // checked for alias substitution. The expansion's own tokens come first
    // (and clear at_command_position), so remember where that word is.
    // An expansion inside the text of an earlier alias that ends in a blank
    // (alias e2='e ' with e an alias) moves that pending position: the alias
    // word was removed and 'inserted' tokens took its place.
    int pending = tok->alias_next_pos > tok->input_pos ? tok->alias_next_pos - 1 + inserted : -1;
    tok->alias_next_pos = check_next ? tok->input_pos + inserted : pending;

    return TOK_OK;
}

/* ============================================================================
 * Main Tokenization Functions
 * ============================================================================ */

tok_status_t tokenizer_process_one_token(tokenizer_t *tok)
{
    Expects_not_null(tok);

    // Check if we have input
    if (tok->input_tokens == NULL || tok->input_pos >= token_list_size(tok->input_tokens))
    {
        return TOK_INCOMPLETE;
    }

    // Get the next input token
    token_t *token = tok->input_tokens->tokens[tok->input_pos];

    // Check if this token is eligible for alias expansion
    if (tok->aliases != NULL && tokenizer_is_alias_eligible(tok, token))
    {
        // Extract the word text
        char *word_text = tokenizer_extract_word_text(token);
        if (word_text != NULL)
        {
            // A reserved word at command position (if, for, while, {, ...)
            // is recognised as such before alias substitution is considered,
            // so an alias of that name never fires there (dash and bash
            // agree). Inside a command prefix (x=1 if ...) it is a plain
            // word and the alias applies.
            bool reserved = !tok->in_cmd_prefix &&
                            token_string_to_reserved_word(word_text) != TOKEN_WORD &&
                            token_string_to_reserved_word(word_text) != TOKEN_IN;
            // Check if there's an alias for this word
            if (!reserved && alias_store_has_name_cstr(tok->aliases, word_text))
            {
                // Check if already expanded (recursion prevention)
                if (!tokenizer_is_alias_expanded(tok, word_text))
                {
                    // Before expanding, we need to remove this token from input
                    // since it will be replaced by the expansion
                    // token_list_remove will destroy the token
                    token_list_remove(tok->input_tokens, tok->input_pos);

                    // Expand the alias (this will insert new tokens at input_pos)
                    tok_status_t status = tokenizer_expand_alias(tok, word_text);
                    xfree(word_text);

                    if (status != TOK_OK)
                    {
                        return status;
                    }

                    // Don't increment input_pos - continue processing from the same position
                    // which now contains the expanded tokens
                    return TOK_OK;
                }
                // else: alias already expanded, treat as normal word (fall through)
            }
            xfree(word_text);
        }
    }

    // The lexer promotes every "name=value" word to an ASSIGNMENT_WORD. POSIX
    // token rule 7b only recognises assignments before the command name, so
    // after it the word is an ordinary argument (e.g. "export FOO=bar").
    if (token_get_type(token) == TOKEN_ASSIGNMENT_WORD)
    {
        /* Only a word in a command's prefix is an assignment. The word after
         * "case" (the subject) or "for" (the variable name) is not, even
         * though the tokenizer is at command position there. */
        bool after_case_or_for = false;
        token_list_t *prev_list = (tok->compound_stack_size > 0) ? tok->buffered_tokens
                                                                  : tok->output_tokens;
        if (token_list_size(prev_list) > 0)
        {
            token_type_t prev = token_get_type(token_list_get(prev_list, token_list_size(prev_list) - 1));
            after_case_or_for = (prev == TOKEN_CASE || prev == TOKEN_FOR);
        }
        /* Nor is a case pattern ("a=b) ..." after "in", ";;", "(" or "|") */
        bool case_pattern = false;
        if (tok->compound_stack_size > 0 &&
            tok->compound_stack[tok->compound_stack_size - 1] == TOKEN_CASE &&
            tok->input_pos + 1 < token_list_size(tok->input_tokens))
        {
            token_type_t next = token_get_type(token_list_get(tok->input_tokens, tok->input_pos + 1));
            case_pattern = (next == TOKEN_RPAREN || next == TOKEN_PIPE);
        }
        if (!tok->at_command_position || after_case_or_for || case_pattern)
            token_demote_assignment(token);
    }

    // No alias expansion - check if this WORD token should be converted to TOKEN_IO_NUMBER
    // A WORD that consists only of digits and is immediately followed by a
    // redirection operator should be an IO_NUMBER
    if (token_get_type(token) == TOKEN_WORD)
    {
        // First, check if this word is a reserved word at command position
        // But only if it wasn't quoted - quoted words are always literal
        if (tok->at_command_position && !tok->in_cmd_prefix && !token_was_quoted(token))
        {
            // Check if we're in a case statement and the next token is ')'
            // If so, this word is a case pattern and should NOT be promoted to a reserved word
            bool is_case_pattern = false;
            if (tok->compound_stack_size > 0 &&
                tok->compound_stack[tok->compound_stack_size - 1] == TOKEN_CASE &&
                tok->input_pos + 1 < token_list_size(tok->input_tokens))
            {
                const token_t *next_token = token_list_get(tok->input_tokens, tok->input_pos + 1);
                if (token_get_type(next_token) == TOKEN_RPAREN)
                {
                    is_case_pattern = true;
                }
            }

            // Check if the previous output token was TOKEN_FOR or TOKEN_CASE
            // If so, this word is a variable/word name and should NOT be promoted
            // We need to check both output_tokens and buffered_tokens
            bool is_loop_var_or_case_word = false;
            token_list_t *list_to_check = (tok->compound_stack_size > 0) ?
                                          tok->buffered_tokens : tok->output_tokens;
            if (token_list_size(list_to_check) > 0)
            {
                const token_t *prev_token = token_list_get(list_to_check,
                                                          token_list_size(list_to_check) - 1);
                token_type_t prev_type = token_get_type(prev_token);
                if (prev_type == TOKEN_FOR || prev_type == TOKEN_CASE)
                {
                    is_loop_var_or_case_word = true;
                }
            }

            if (!is_case_pattern && !is_loop_var_or_case_word)
            {
                char *word_text = tokenizer_extract_word_text(token);
                if (word_text != NULL)
                {
                    token_type_t reserved_type = token_string_to_reserved_word(word_text);
                    /* Exclude 'in' from automatic promotion - it's context-sensitive.
                     * The parser will recognize 'in' explicitly in for/case contexts. */
                    if (reserved_type != TOKEN_WORD && reserved_type != TOKEN_IN)
                    {
                        // Convert TOKEN_WORD to reserved word token
                        token_set_type(token, reserved_type);
                        xfree(word_text);
                        // Add token to output and update position
                        goto add_token;
                    }
                    xfree(word_text);
                }
            }
        }

        // Check if next token is a redirection operator
        if (tok->input_pos + 1 < token_list_size(tok->input_tokens))
        {
            const token_t *next_token = token_list_get(tok->input_tokens, tok->input_pos + 1);
            token_type_t next_type = token_get_type(next_token);

            // List of redirection operators
            bool is_redir = (next_type == TOKEN_LESS ||
                           next_type == TOKEN_GREATER ||
                           next_type == TOKEN_DGREAT ||
                           next_type == TOKEN_DLESS ||
                           next_type == TOKEN_DLESSDASH ||
                           next_type == TOKEN_LESSAND ||
                           next_type == TOKEN_GREATAND ||
                           next_type == TOKEN_LESSGREAT ||
                           next_type == TOKEN_CLOBBER);

            if (is_redir)
            {
                // Check if the word is all digits
                char *word_text = tokenizer_extract_word_text(token);
                if (word_text != NULL && strlen(word_text) > 0)
                {
                    bool all_digits = true;
                    for (int i = 0; word_text[i] != '\0'; i++)
                    {
                        if (!isdigit((unsigned char)word_text[i]))
                        {
                            all_digits = false;
                            break;
                        }
                    }

                    // POSIX 2.7: only digits immediately preceding the
                    // operator form an IO_NUMBER ("2>&1 >f": the 1 is a word).
                    bool adjacent =
                        token_get_first_line(next_token) == token_get_first_line(token) &&
                        token_get_first_column(next_token) ==
                            token_get_first_column(token) + (int)strlen(word_text);
                    if (all_digits && adjacent)
                    {
                        // This word is the IO_NUMBER of the redirection that
                        // follows: convert the word itself (the parser expects
                        // IO_NUMBER followed by the operator token).
                        int io_num = atoi(word_text);
                        token_set_type(token, TOKEN_IO_NUMBER);
                        token_set_io_number(token, io_num);
                        xfree(word_text);
                        goto add_token;
                    }
                }
                xfree(word_text);
            }
        }
    }

add_token:
    // Track compound command nesting with a stack
    token_type_t type = token_get_type(token);

    /* "for" and "case" must be followed by a name. Reporting that here makes
     * "for<newline>" a syntax error at once instead of an incomplete command
     * that swallows input until a "done". */
    if (tok->compound_stack_size > 0 && token_list_size(tok->buffered_tokens) > 0)
    {
        token_type_t prev = token_get_type(
            token_list_get(tok->buffered_tokens, token_list_size(tok->buffered_tokens) - 1));
        if ((prev == TOKEN_FOR || prev == TOKEN_CASE) && type != TOKEN_WORD)
        {
            tokenizer_set_error(tok, "expected a name after '%s'", prev == TOKEN_FOR ? "for" : "case");
            return TOK_ERROR;
        }
    }

    // Determine current buffering state BEFORE processing this token
    bool should_buffer_before = (tok->compound_stack_size > 0 || token_list_size(tok->buffered_tokens) > 0);

    // Special handling for function definitions: WORD ( ) compound_command
    // When we see '(' after a WORD, check if this is a function definition
    if (type == TOKEN_LPAREN && !should_buffer_before)
    {
        // Check if previous token in output is a WORD
        int output_size = token_list_size(tok->output_tokens);
        if (output_size > 0)
        {
            const token_t *prev_token = token_list_get(tok->output_tokens, output_size - 1);
            if (token_get_type(prev_token) == TOKEN_WORD)
            {
                // Look ahead to see if next token is RPAREN
                if (tok->input_pos + 1 < token_list_size(tok->input_tokens))
                {
                    const token_t *next_token = token_list_get(tok->input_tokens, tok->input_pos + 1);
                    if (token_get_type(next_token) == TOKEN_RPAREN)
                    {
                        // This is a function definition pattern: word ( )
                        // Retroactively move the WORD from output to buffer
                        token_t *word_token = tok->output_tokens->tokens[output_size - 1];
                        tok->output_tokens->tokens[output_size - 1] = NULL;
                        tok->output_tokens->size--;
                        token_list_append(tok->buffered_tokens, word_token);

                        // Now we're buffering
                        should_buffer_before = true;
                    }
                }
            }
        }
    }

    // Opening keywords that start compound commands
    // Note: TOKEN_LPAREN/RPAREN are NOT tracked here because:
    // - For subshells ( ), the parser handles the complete construct
    // - For function definitions foo() {...}, only the {...} body is a compound command
    //
    // Middle keywords (then/elif/else/do) are NOT validated here - that's the parser's job.
    // The tokenizer only tracks opening/closing for buffering purposes.
    if (type == TOKEN_IF || type == TOKEN_WHILE || type == TOKEN_UNTIL ||
        type == TOKEN_FOR || type == TOKEN_CASE || type == TOKEN_LBRACE)
    {
        tokenizer_push_compound(tok, type);
    }

    // Closing keywords that end compound commands
    if (type == TOKEN_FI || type == TOKEN_DONE || type == TOKEN_ESAC ||
        type == TOKEN_RBRACE)
    {
        if (!tokenizer_pop_compound(tok, type))
        {
            // Mismatch error - error message already set by tokenizer_pop_compound
            return TOK_ERROR;
        }
    }

    // Decide where to add the token:
    // - If we were buffering before, OR compound_stack_size > 0 after processing, add to buffer
    // - This ensures that closing tokens (like 'fi') that pop the stack still go to buffer
    //   if they're part of a nested structure
    token_list_t *target_list;
    if (should_buffer_before || tok->compound_stack_size > 0)
    {
        target_list = tok->buffered_tokens;
    }
    else
    {
        target_list = tok->output_tokens;
    }

    // Add token to target list and move to next
    tok->input_pos++;
    token_list_append(target_list, token);

    // Update command position for next token
    tokenizer_update_command_position(tok, token);

    return TOK_OK;
}

tok_status_t tokenizer_process(tokenizer_t *tok, token_list_t *input_tokens, token_list_t *output_tokens)
{
    return_val_if_null(tok, TOK_INTERNAL_ERROR);
    return_val_if_null(input_tokens, TOK_INTERNAL_ERROR);
    return_val_if_null(output_tokens, TOK_INTERNAL_ERROR);

    log_debug("tokenizer_process: START - compound_stack_size=%d, buffered=%d, input=%d",
              tok->compound_stack_size,
              token_list_size(tok->buffered_tokens),
              token_list_size(input_tokens));

    // Set up the context
    tok->input_tokens = input_tokens;
    tok->input_pos = 0;
    tok->alias_next_pos = -1;
    tok->output_tokens = output_tokens;
    /* at_command_position carries over from the previous call: the input
     * normally ends with a newline (which puts the tokenizer back at command
     * position), but a line can arrive in pieces, e.g. the words after
     * "cat <<EOF;" only once the here-document body has been read */
    tokenizer_clear_expanded_aliases(tok);
    tokenizer_clear_error(tok);

    // Process all tokens
    tok_status_t status;
    while (tok->input_pos < token_list_size(tok->input_tokens))
    {
        status = tokenizer_process_one_token(tok);
        if (status != TOK_OK)
        {
            /* Tokens before input_pos were moved to the output or buffer lists
             * and are owned there now; drop them from the input list so that
             * the caller's destroy of the input does not free them twice. The
             * token that failed and the ones after it stay with the input. */
            if (status == TOK_ERROR)
                tok->at_command_position = true; /* the next input starts afresh */
            int moved = tok->input_pos;
            int remaining = token_list_size(input_tokens) - moved;
            for (int i = 0; i < remaining; i++)
                input_tokens->tokens[i] = input_tokens->tokens[i + moved];
            input_tokens->size = remaining;
            tok->input_tokens = NULL;
            tok->output_tokens = NULL;
            tok->input_pos = 0;
            tok->alias_next_pos = -1;
            return status;
        }
    }

    // Check if we have unclosed compound commands
    if (tok->compound_stack_size > 0)
    {
        // Build a helpful error message showing what's unclosed
        string_t *error_msg = string_create_from_cstr("Unclosed compound command(s): ");
        for (int i = 0; i < tok->compound_stack_size; i++)
        {
            if (i > 0)
                string_append_cstr(error_msg, ", ");
            string_append_cstr(error_msg, "'");
            string_append_cstr(error_msg, tokenizer_token_name(tok->compound_stack[i]));
            string_append_cstr(error_msg, "'");
        }
        tokenizer_set_error(tok, "%s", string_cstr(error_msg));
        string_destroy(&error_msg);

        // Compound commands are incomplete - keep tokens in buffer
        // Clear the input tokens array without destroying the tokens
        // (they've been transferred to buffered_tokens)
        token_list_release_tokens(input_tokens);

        // Clean up context but preserve compound_stack and buffered_tokens for next call
        tok->input_tokens = NULL;
        tok->output_tokens = NULL;
        tok->input_pos = 0;
        tok->alias_next_pos = -1;

        log_debug("tokenizer_process: END - compound_stack_size=%d, buffered=%d, status=INCOMPLETE",
                  tok->compound_stack_size,
                  token_list_size(tok->buffered_tokens));

        // Signal that more input is needed to complete the compound command
        return TOK_INCOMPLETE;
    }

    // Compound command is complete (depth == 0)
    // Flush any buffered tokens to output
    int buffered_count = token_list_size(tok->buffered_tokens);
    if (buffered_count > 0)
    {
        // Transfer all buffered tokens to output
        for (int i = 0; i < buffered_count; i++)
        {
            /* Ownership moves from the buffer to the output list */
            token_t *buffered_token = tok->buffered_tokens->tokens[i];
            token_list_append(tok->output_tokens, buffered_token);
        }
        // Clear the buffer without destroying tokens (they're now in output)
        token_list_release_tokens(tok->buffered_tokens);
    }

    // Clear the input tokens array without destroying the tokens
    // (they've been transferred to output)
    // This prevents double-free when the caller destroys input_tokens
    token_list_release_tokens(input_tokens);

    // Clean up context
    tok->input_tokens = NULL;
    tok->output_tokens = NULL;
    tok->input_pos = 0;
    tok->alias_next_pos = -1;

    log_debug("tokenizer_process: END - compound_stack_size=%d, buffered=%d, output=%d, status=OK",
              tok->compound_stack_size,
              token_list_size(tok->buffered_tokens),
              token_list_size(output_tokens));

    return TOK_OK;
}

#ifdef _MSC_VER
#pragma warning(pop)
#endif
