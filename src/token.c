#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include "token.h"
#include "logging.h"
#include "miga/xalloc.h"
#include <limits.h>
#include <stdlib.h>
#include <string.h>

/* ============================================================================
 * Constants
 * ============================================================================ */

#define INITIAL_LIST_CAPACITY 8

/* ============================================================================
 * Token Lifecycle Functions
 * ============================================================================ */

token_t *token_create(token_type_t type)
{
    token_t *token = (token_t *)xcalloc(1, sizeof(token_t));

    token->type = type;
    if (type == TOKEN_WORD)
    {
        token->parts = part_list_create();
    }
    return token;
}

// Deep copy
token_t *token_clone(const token_t *other)
{
    if (!other)
        return NULL;

    token_t *new_token = token_create(other->type);
    if (!new_token)
        return NULL;
    new_token->first_line = other->first_line;
    new_token->first_column = other->first_column;
    new_token->last_line = other->last_line;
    new_token->last_column = other->last_column;
    new_token->io_number = other->io_number;
    new_token->heredoc_delim_quoted = other->heredoc_delim_quoted;
    new_token->needs_expansion = other->needs_expansion;
    new_token->needs_field_splitting = other->needs_field_splitting;
    new_token->needs_pathname_expansion = other->needs_pathname_expansion;
    new_token->was_quoted = other->was_quoted;
    new_token->has_equals_before_quote = other->has_equals_before_quote;
    if (other->io_location)
        new_token->io_location = string_create_from(other->io_location);
    if (other->heredoc_delimiter)
        new_token->heredoc_delimiter = string_create_from(other->heredoc_delimiter);
    if (other->heredoc_content)
        new_token->heredoc_content = string_create_from(other->heredoc_content);
    if (other->assignment_name)
        new_token->assignment_name = string_create_from(other->assignment_name);
    if (other->assignment_value)
    {
        new_token->assignment_value = part_list_create();
        if (!new_token->assignment_value)
        {
            token_destroy(&new_token);
            return NULL;
        }
        for (int i = 0; i < other->assignment_value->size; i++)
        {
            part_t *prt = part_clone(other->assignment_value->parts[i]);
            if (!prt || part_list_append(new_token->assignment_value, prt) != 0)
            {
                token_destroy(&new_token);
                return NULL;
            }
        }
    }
    if (other->parts)
    {
        /* token_create() already gives TOKEN_WORD an empty part list */
        if (!new_token->parts)
            new_token->parts = part_list_create();
        for (int i = 0; i < other->parts->size; i++)
        {
            part_t *prt = part_clone(other->parts->parts[i]);
            if (!prt || part_list_append(new_token->parts, prt) != 0)
            {
                token_destroy(&new_token);
                return NULL;
            }
        }
    }
    return new_token;
}

token_t *token_create_word(void)
{
    return token_create(TOKEN_WORD);
}

void token_destroy(token_t **token)
{
    Expects_not_null(token);
    token_t *t = *token;
    Expects_not_null(t);

    if (t->parts != NULL)
        part_list_destroy(&t->parts);

    if (t->io_location != NULL)
        string_destroy(&t->io_location);

    if (t->heredoc_delimiter != NULL)
        string_destroy(&t->heredoc_delimiter);

    if (t->heredoc_content != NULL)
        string_destroy(&t->heredoc_content);

    if (t->io_location != NULL)
        string_destroy(&t->io_location);

    if (t->assignment_name != NULL)
        string_destroy(&t->assignment_name);

    if (t->assignment_value != NULL)
        part_list_destroy(&t->assignment_value);

    xfree(t);
    *token = NULL;
}

/* ============================================================================
 * Token Accessors
 * ============================================================================ */

token_type_t token_get_type(const token_t *token)
{
    Expects_not_null(token);
    return token->type;
}

void token_set_type(token_t *token, token_type_t type)
{
    Expects_not_null(token);
    token->type = type;
}

part_list_t *token_get_parts(token_t *token)
{
    Expects_not_null(token);
    return token->parts;
}

const part_list_t *token_get_parts_const(const token_t *token)
{
    Expects_not_null(token);
    return token->parts;
}

int token_part_count(const token_t *token)
{
    Expects_not_null(token);
    Expects_not_null(token->parts);

    return token->parts->size;
}

part_t *token_get_part(const token_t *token, int index)
{
    Expects_not_null(token);
    Expects_not_null(token->parts);
    Expects_lt(index, token->parts->size);

    return token->parts->parts[index];
}

int token_get_io_number(const token_t *token)
{
    Expects_not_null(token);
    if (token->type != TOKEN_IO_NUMBER)
        return -1;
    return token->io_number;
}

void token_set_io_number(token_t *token, int io_number)
{
    Expects_not_null(token);
    token->io_number = io_number;
}

const string_t *token_get_io_location(const token_t *token)
{
    Expects_not_null(token);
    if (token->type != TOKEN_IO_LOCATION)
        return NULL;
    return token->io_location;
}

void token_set_io_location(token_t *token, string_t *location)
{
    Expects_not_null(token);
    if (token->io_location != NULL)
    {
        string_destroy(&token->io_location);
    }
    token->io_location = location;
}

bool token_is_last_part_literal(const token_t *token)
{
    Expects_not_null(token);
    Expects_not_null(token->parts);
    Expects_gt(token->parts->size, 0);

    part_t *last_part = token->parts->parts[token->parts->size - 1];
    return last_part->type == PART_LITERAL;
}

bool token_was_quoted(const token_t *token)
{
    Expects_not_null(token);

#ifdef DEBUG
    if (token->type == TOKEN_WORD)
    {
        Expects_not_null(token->parts);
        int part_count = (int)token->parts->size;
        part_t **parts = token->parts->parts;
        for (int i = 0; i < part_count; i++)
        {
            if (parts[i]->was_single_quoted || parts[i]->was_double_quoted)
            {
                Expects(token->was_quoted);
            }
        }
    }
#endif
    return token->was_quoted;
}

void token_set_quoted(token_t *token, bool was_quoted)
{
    Expects_not_null(token);
    token->was_quoted = was_quoted;
}

bool token_needs_expansion(const token_t *token)
{
    Expects_not_null(token);
    return token->needs_expansion;
}

bool token_needs_field_splitting(const token_t *token)
{
    Expects_not_null(token);
    return token->needs_field_splitting;
}

bool token_needs_pathname_expansion(const token_t *token)
{
    Expects_not_null(token);
    return token->needs_pathname_expansion;
}

string_t *token_get_all_text(const token_t *token)
{
    Expects_not_null(token);
    Expects_eq(token->type, TOKEN_WORD);
    Expects_not_null(token->parts);

    string_t *result = string_create();

    for (int i = 0; i < token->parts->size; i++)
    {
        part_t *part = token->parts->parts[i];
        Expects_not_null(part);
        if (part->text != NULL)
        {
            string_append(result, part->text);
        }
    }

    return result;
}

/* ============================================================================
 * Token Part Management
 * ============================================================================ */

void token_add_part(token_t *token, part_t *part)
{
    Expects_not_null(token);
    Expects_eq(token->type, TOKEN_WORD);
    Expects_not_null(token->parts);
    Expects_not_null(part);

    part_list_append(token->parts, part);
}

void token_add_literal_part(token_t *token, const string_t *text)
{
    Expects_not_null(token);
    Expects_not_null(text);

    token_add_part(token, part_create_literal(text));
}

void token_append_parameter(token_t *token, const string_t *param_name)
{
    Expects_not_null(token);
    Expects_not_null(param_name);

    token_add_part(token, part_create_parameter(param_name));
    token->needs_expansion = true;
    token->needs_field_splitting = true;
}

void token_append_command_subst(token_t *token, const string_t *expr_text)
{
    Expects_not_null(token);
    Expects_not_null(expr_text);

    token_add_part(token, part_create_command_subst(expr_text));
    token->needs_expansion = true;
    token->needs_field_splitting = true;
}

void token_append_arithmetic(token_t *token, const string_t *expr_text)
{
    Expects_not_null(token);
    Expects_not_null(expr_text);

    token_add_part(token, part_create_arithmetic(expr_text));
    token->needs_expansion = true;
    token->needs_field_splitting = true;
}

void token_append_tilde(token_t *token, const string_t *text)
{
    Expects_not_null(token);
    Expects_not_null(text);

    token_add_part(token, part_create_tilde(text));
    token->needs_expansion = true;
}

static bool string_contains_glob(const string_t *str)
{
    Expects_not_null(str);
    Expects_not_null(str->data);

    return (string_find_cstr(str, "*") != -1 ||
            string_find_cstr(str, "?") != -1 ||
            string_find_cstr(str, "[") != -1);
}

void token_recompute_expansion_flags(token_t *token)
{
    Expects_not_null(token);

    // Reset all flags
    token->needs_expansion = false;
    token->needs_field_splitting = false;
    token->needs_pathname_expansion = false;

    if (token->type != TOKEN_WORD || token->parts == NULL)
    {
        return;
    }

    for (int i = 0; i < token->parts->size; i++)
    {
        part_t *part = token->parts->parts[i];
        if (part == NULL)
            continue;

        switch (part->type)
        {
        case PART_PARAMETER:
        case PART_COMMAND_SUBST:
        case PART_ARITHMETIC:
            token->needs_expansion = true;
            // If not quoted, field splitting applies
            if (!part->was_single_quoted && !part->was_double_quoted)
            {
                token->needs_field_splitting = true;
            }
            break;

        case PART_TILDE:
            token->needs_expansion = true;
            break;

        case PART_LITERAL:
            if (!part->was_single_quoted && !part->was_double_quoted)
            {
                // crude check for glob characters
                const string_t *txt = part->text;
                if (txt != NULL && string_contains_glob(txt))
                {
                    token->needs_pathname_expansion = true;
                }
            }
            break;
        }
    }
}

void token_append_char_to_last_literal_part(token_t *token, char c)
{
    Expects_not_null(token);
    Expects_eq(token->type, TOKEN_WORD);
    Expects_not_null(token->parts);
    Expects_gt(token->parts->size, 0);

    part_t *last_part = token->parts->parts[token->parts->size - 1];

    Expects_not_null(last_part);
    Expects_eq(last_part->type, PART_LITERAL);

    string_append_char(last_part->text, c);
}

void token_append_cstr_to_last_literal_part(token_t *token, const char *str)
{
    Expects_not_null(token);
    Expects_eq(token->type, TOKEN_WORD);
    Expects_not_null(token->parts);
    Expects_gt(token->parts->size, 0);
    Expects_not_null(str);
    Expects_gt(strlen(str), 0);

    part_t *last_part = token->parts->parts[token->parts->size - 1];

    Expects_not_null(last_part);
    Expects_eq(last_part->type, PART_LITERAL);
    string_append_cstr(last_part->text, str);
}

/* ============================================================================
 * Reserved Word Recognition
 * ============================================================================ */

struct reserved_word_entry
{
    const char *word;
    token_type_t type;
    int32_t padding;
};

static struct reserved_word_entry reserved_words[] = {
    {"if", TOKEN_IF},     {"then", TOKEN_THEN},   {"else", TOKEN_ELSE},   {"elif", TOKEN_ELIF},
    {"fi", TOKEN_FI},     {"do", TOKEN_DO},       {"done", TOKEN_DONE},   {"case", TOKEN_CASE},
    {"esac", TOKEN_ESAC}, {"while", TOKEN_WHILE}, {"until", TOKEN_UNTIL}, {"for", TOKEN_FOR},
    {"in", TOKEN_IN},     {"{", TOKEN_LBRACE},    {"}", TOKEN_RBRACE},    {"!", TOKEN_BANG},
    {NULL, TOKEN_WORD} // sentinel
};

void token_demote_assignment(token_t *tok)
{
    Expects_not_null(tok);
    if (token_get_type(tok) != TOKEN_ASSIGNMENT_WORD)
        return;

    /* Rebuild the parts: a literal "name=" merged with the first value part
     * when that is an unquoted literal (which is how the lexer split it),
     * followed by the remaining value parts. */
    string_t *lead = string_create_from(tok->assignment_name);
    string_append_char(lead, '=');

    part_list_t *value = tok->assignment_value;
    int n = value ? part_list_size(value) : 0;
    int first = 0;
    if (n > 0)
    {
        part_t *p0 = part_list_get(value, 0);
        if (part_get_type(p0) == PART_LITERAL && !p0->was_single_quoted && !p0->was_double_quoted)
        {
            string_append(lead, p0->text);
            part_destroy(&p0);
            value->parts[0] = NULL;
            first = 1;
        }
    }

    /* token_add_part() requires a WORD token */
    tok->type = TOKEN_WORD;

    part_t *lead_part = part_create_literal(lead);
    string_destroy(&lead);
    token_add_part(tok, lead_part);
    for (int i = first; i < n; i++)
    {
        part_t *p = part_list_get(value, i);
        value->parts[i] = NULL;
        token_add_part(tok, p);
    }
    if (value)
    {
        value->size = 0;
        part_list_destroy(&tok->assignment_value);
    }
    tok->assignment_value = NULL;
    string_destroy(&tok->assignment_name);
    tok->assignment_name = NULL;
    token_recompute_expansion_flags(tok);
}

bool token_try_promote_to_reserved_word(token_t *tok, bool allow_in)
{
    Expects_not_null(tok);
    Expects_eq(token_get_type(tok), TOKEN_WORD);

    // A reserved word must be a single literal part
    // and not quoted.
    if (token_was_quoted(tok) || token_part_count(tok) != 1)
        return false;

    const part_t *first_part = tok->parts->parts[0];

    // Only literal parts can be reserved words
    if (part_get_type(first_part) != PART_LITERAL)
        return false;

    const char *word = string_cstr(first_part->text);
    struct reserved_word_entry *p;
    token_type_t new_type = TOKEN_WORD;
    for (p = reserved_words; p->word != NULL; p++)
    {
        if (strcmp(word, p->word) == 0)
        {
            // Special case: "in" only in proper context
            if (p->type == TOKEN_IN && !allow_in)
                continue;
            new_type = p->type;
            break;
        }
    }
    if (new_type != TOKEN_WORD)
    {
        tok->type = new_type;
        // Now that we've specialized the token,
        // we no longer need the parts. Is it worth freeing them here?
        return true;
    }
    return false;
}

static bool token_try_promote_to_word_str_to_token(token_t *tok, const char* target_word, token_type_t target_type)
{
    Expects_not_null(tok);
    Expects_eq(token_get_type(tok), TOKEN_WORD);

    // A reserved word must be a single literal part
    // and not quoted.
    if (token_was_quoted(tok) || token_part_count(tok) != 1)
        return false;

    const part_t *first_part = tok->parts->parts[0];

    // Only literal parts can be reserved words
    if (part_get_type(first_part) != PART_LITERAL)
        return false;

    const char *word = string_cstr(first_part->text);
    if (strcmp(word, target_word) == 0)
    {
        tok->type = target_type;
        part_list_destroy(&tok->parts);
        return true;
    }
    return false;
}

bool token_try_promote_to_bang(token_t *tok)
{
    return token_try_promote_to_word_str_to_token(tok, "!", TOKEN_BANG);
}

bool token_try_promote_to_lbrace(token_t *tok)
{
    return token_try_promote_to_word_str_to_token(tok, "{", TOKEN_LBRACE);
}

bool token_try_promote_to_if(token_t *tok)
{
    return token_try_promote_to_word_str_to_token(tok, "if", TOKEN_IF);
}

bool token_try_promote_to_elif(token_t *tok)
{
    return token_try_promote_to_word_str_to_token(tok, "elif", TOKEN_ELIF);
}

bool token_try_promote_to_else(token_t *tok)
{
    return token_try_promote_to_word_str_to_token(tok, "else", TOKEN_ELSE);
}

bool token_try_promote_to_then(token_t *tok)
{
    return token_try_promote_to_word_str_to_token(tok, "then", TOKEN_THEN);
}

bool token_try_promote_to_fi(token_t *tok)
{
    return token_try_promote_to_word_str_to_token(tok, "fi", TOKEN_FI);
}

bool token_try_promote_to_while(token_t *tok)
{
    return token_try_promote_to_word_str_to_token(tok, "while", TOKEN_WHILE);
}

bool token_try_promote_to_until(token_t *tok)
{
    return token_try_promote_to_word_str_to_token(tok, "until", TOKEN_UNTIL);
}

bool token_try_promote_to_for(token_t *tok)
{
    return token_try_promote_to_word_str_to_token(tok, "for", TOKEN_FOR);
}

bool token_try_promote_to_case(token_t *tok)
{
    return token_try_promote_to_word_str_to_token(tok, "case", TOKEN_CASE);
}

bool token_try_promote_to_do(token_t *tok)
{
    return token_try_promote_to_word_str_to_token(tok, "do", TOKEN_DO);
}

bool token_try_promote_to_in(token_t *tok)
{
    return token_try_promote_to_word_str_to_token(tok, "in", TOKEN_IN);
}

bool token_try_promote_to_done(token_t *tok)
{
    return token_try_promote_to_word_str_to_token(tok, "done", TOKEN_DONE);
}

bool token_try_promote_to_esac(token_t *tok)
{
    return token_try_promote_to_word_str_to_token(tok, "esac", TOKEN_ESAC);
}

bool token_try_promote_to_rbrace(token_t *tok)
{
    return token_try_promote_to_word_str_to_token(tok, "}", TOKEN_RBRACE);
}
/* ============================================================================
 * Token Location Tracking
 * ============================================================================ */

void token_set_location(token_t *token, int first_line, int first_column, int last_line,
                        int last_column)
{
    Expects_not_null(token);

    token->first_line = first_line;
    token->first_column = first_column;
    token->last_line = last_line;
    token->last_column = last_column;
}

int token_get_first_line(const token_t *token)
{
    Expects_not_null(token);

    return token->first_line;
}

int token_get_first_column(const token_t *token)
{
    Expects_not_null(token);

    return token->first_column;
}

/* ============================================================================
 * Token Utility Functions
 * ============================================================================ */

const char *token_type_to_cstr(token_type_t type)
{
    switch (type)
    {
    case TOKEN_EOF:
        return "EOF";
    case TOKEN_WORD:
        return "WORD";
    case TOKEN_AND_IF:
        return "&&";
    case TOKEN_OR_IF:
        return "||";
    case TOKEN_DSEMI:
        return ";;";
    case TOKEN_DLESS:
        return "<<";
    case TOKEN_DGREAT:
        return ">>";
    case TOKEN_LESSAND:
        return "<&";
    case TOKEN_GREATAND:
        return ">&";
    case TOKEN_LESSGREAT:
        return "<>";
    case TOKEN_DLESSDASH:
        return "<<-";
    case TOKEN_CLOBBER:
        return ">|";
    case TOKEN_SEMIAND:
        return ";&";
    case TOKEN_PIPE:
        return "|";
    case TOKEN_SEMI:
        return ";";
    case TOKEN_AMPER:
        return "&";
    case TOKEN_LPAREN:
        return "(";
    case TOKEN_RPAREN:
        return ")";
    case TOKEN_GREATER:
        return ">";
    case TOKEN_LESS:
        return "<";
    case TOKEN_IF:
        return "if";
    case TOKEN_THEN:
        return "then";
    case TOKEN_ELSE:
        return "else";
    case TOKEN_ELIF:
        return "elif";
    case TOKEN_FI:
        return "fi";
    case TOKEN_DO:
        return "do";
    case TOKEN_DONE:
        return "done";
    case TOKEN_CASE:
        return "case";
    case TOKEN_ESAC:
        return "esac";
    case TOKEN_WHILE:
        return "while";
    case TOKEN_UNTIL:
        return "until";
    case TOKEN_FOR:
        return "for";
    case TOKEN_IN:
        return "in";
    case TOKEN_BANG:
        return "!";
    case TOKEN_LBRACE:
        return "{";
    case TOKEN_RBRACE:
        return "}";
    case TOKEN_NEWLINE:
        return "NEWLINE";
    case TOKEN_IO_NUMBER:
        return "IO_NUMBER";
    case TOKEN_IO_LOCATION:
        return "IO_LOCATION";
    case TOKEN_ASSIGNMENT_WORD:
        return "ASSIGNMENT_WORD";
    case TOKEN_REDIRECT:
        return "REDIRECT";
    case TOKEN_END_OF_HEREDOC:
        return "END_OF_HEREDOC";
    case TOKEN_TYPE_COUNT:
        return "TYPE_COUNT";
    default:
        return "UNKNOWN";
    }
}

/* This returns a newly allocated DEBUG TREE representation of the token */
string_t *token_to_string(const token_t *token)
{
    Expects_not_null(token);

    string_t *result = string_create();

    string_append_cstr(result, "Token(");
    string_append_cstr(result, token_type_to_cstr(token->type));

    if (token->type == TOKEN_WORD && token->parts != NULL)
    {
        string_append_cstr(result, ", parts=[");
        for (int i = 0; i < token->parts->size; i++)
        {
            if (i > 0)
            {
                string_append_cstr(result, ", ");
            }
            string_t *part_str = part_to_string(token->parts->parts[i]);
            string_append(result, part_str);
            string_destroy(&part_str);
        }
        string_append_cstr(result, "]");
    }
    if (token->type == TOKEN_ASSIGNMENT_WORD)
    {
        string_append_cstr(result, ", name=");
        string_append(result, token->assignment_name);
        string_append_cstr(result, ", value=[");
        for (int i = 0; i < token->assignment_value->size; i++)
        {
            if (i > 0)
            {
                string_append_cstr(result, ", ");
            }
            string_t *part_str = part_to_string(token->assignment_value->parts[i]);
            string_append(result, part_str);
            string_destroy(&part_str);
        }
        string_append_cstr(result, "]");
    }

    string_append_cstr(result, ")");
    return result;
}

/* This returns a representation of how the token might have looked like in its
 * input form */
/* Append the shell source text of one part of a word (for job listings and
 * other command text shown to the user). */
static void append_part_source(string_t *out, const part_t *part)
{
    switch (part->type)
    {
    case PART_LITERAL:
        if (part->was_single_quoted)
        {
            string_append_char(out, '\'');
            string_append(out, part->text);
            string_append_char(out, '\'');
        }
        else if (part->was_double_quoted)
        {
            string_append_char(out, '"');
            for (const char *c = string_cstr(part->text); *c; c++)
            {
                if (*c == '"' || *c == '\\' || *c == '$' || *c == '`')
                    string_append_char(out, '\\');
                string_append_char(out, *c);
            }
            string_append_char(out, '"');
        }
        else if (part->text)
            string_append(out, part->text);
        return;
    case PART_PARAMETER: {
        const char *op = NULL;
        switch (part->param_kind)
        {
        case PARAM_USE_DEFAULT: op = part->has_colon ? ":-" : "-"; break;
        case PARAM_ASSIGN_DEFAULT: op = part->has_colon ? ":=" : "="; break;
        case PARAM_ERROR_IF_UNSET: op = part->has_colon ? ":?" : "?"; break;
        case PARAM_USE_ALTERNATE: op = part->has_colon ? ":+" : "+"; break;
        case PARAM_REMOVE_SMALL_SUFFIX: op = "%"; break;
        case PARAM_REMOVE_LARGE_SUFFIX: op = "%%"; break;
        case PARAM_REMOVE_SMALL_PREFIX: op = "#"; break;
        case PARAM_REMOVE_LARGE_PREFIX: op = "##"; break;
        case PARAM_PLAIN:
        case PARAM_LENGTH:
        case PARAM_INDIRECT:
        default: break;
        }
        if (part->was_double_quoted)
            string_append_char(out, '"');
        if (part->param_kind == PARAM_PLAIN)
        {
            string_append_cstr(out, "${");
            string_append(out, part->param_name);
            string_append_char(out, '}');
        }
        else if (part->param_kind == PARAM_LENGTH)
        {
            string_append_cstr(out, "${#");
            string_append(out, part->param_name);
            string_append_char(out, '}');
        }
        else
        {
            string_append_cstr(out, "${");
            string_append(out, part->param_name);
            if (op)
                string_append_cstr(out, op);
            if (part->word)
                string_append(out, part->word);
            string_append_char(out, '}');
        }
        if (part->was_double_quoted)
            string_append_char(out, '"');
        return;
    }
    case PART_COMMAND_SUBST:
        string_append_cstr(out, part->was_double_quoted ? "\"$(" : "$(");
        if (part->text)
            string_append(out, part->text);
        string_append_cstr(out, part->was_double_quoted ? ")\"" : ")");
        return;
    case PART_ARITHMETIC:
        string_append_cstr(out, part->was_double_quoted ? "\"$((" : "$((");
        if (part->text)
            string_append(out, part->text);
        string_append_cstr(out, part->was_double_quoted ? "))\"" : "))");
        return;
    case PART_TILDE:
    default:
        if (part->text)
            string_append(out, part->text);
        return;
    }
}

string_t* token_to_cmd_string(const token_t* token)
{
    Expects_not_null(token);
    string_t* result = string_create();
    if (token->type == TOKEN_WORD && token->parts != NULL)
    {
        for (int i = 0; i < token->parts->size; i++)
            append_part_source(result, token->parts->parts[i]);
    }
    else if (token->type == TOKEN_ASSIGNMENT_WORD)
    {
        string_append(result, token->assignment_name);
        string_append_cstr(result, "=");
        for (int i = 0; i < token->assignment_value->size; i++)
            append_part_source(result, token->assignment_value->parts[i]);
    }
    else if (token->type == TOKEN_IO_NUMBER)
    {
        char buffer[32];
        snprintf(buffer, sizeof(buffer), "%d", token->io_number);
        string_append_cstr(result, buffer);
    }
    else if (token->type == TOKEN_IO_LOCATION && token->io_location != NULL)
    {
        string_append_cstr(result, "{");
        string_append(result, token->io_location);
        string_append_cstr(result, "}");
    }
    else
    {
        string_append_cstr(result, token_type_to_cstr(token->type));
    }
    return result;
}

bool token_is_reserved_word(const char *word)
{
    Expects_not_null(word);

    return (strcmp(word, "if") == 0 || strcmp(word, "then") == 0 || strcmp(word, "else") == 0 ||
            strcmp(word, "elif") == 0 || strcmp(word, "fi") == 0 || strcmp(word, "do") == 0 ||
            strcmp(word, "done") == 0 || strcmp(word, "case") == 0 || strcmp(word, "esac") == 0 ||
            strcmp(word, "while") == 0 || strcmp(word, "until") == 0 || strcmp(word, "for") == 0 ||
            strcmp(word, "in") == 0 || strcmp(word, "{") == 0 || strcmp(word, "}") == 0 ||
            strcmp(word, "!") == 0);
}

token_type_t token_string_to_reserved_word(const char *word)
{
    Expects_not_null(word);

    if (strcmp(word, "if") == 0)
        return TOKEN_IF;
    if (strcmp(word, "then") == 0)
        return TOKEN_THEN;
    if (strcmp(word, "else") == 0)
        return TOKEN_ELSE;
    if (strcmp(word, "elif") == 0)
        return TOKEN_ELIF;
    if (strcmp(word, "fi") == 0)
        return TOKEN_FI;
    if (strcmp(word, "do") == 0)
        return TOKEN_DO;
    if (strcmp(word, "done") == 0)
        return TOKEN_DONE;
    if (strcmp(word, "case") == 0)
        return TOKEN_CASE;
    if (strcmp(word, "esac") == 0)
        return TOKEN_ESAC;
    if (strcmp(word, "while") == 0)
        return TOKEN_WHILE;
    if (strcmp(word, "until") == 0)
        return TOKEN_UNTIL;
    if (strcmp(word, "for") == 0)
        return TOKEN_FOR;
    if (strcmp(word, "in") == 0)
        return TOKEN_IN;
    if (strcmp(word, "{") == 0)
        return TOKEN_LBRACE;
    if (strcmp(word, "}") == 0)
        return TOKEN_RBRACE;
    if (strcmp(word, "!") == 0)
        return TOKEN_BANG;

    return TOKEN_WORD;
}

bool token_is_operator(const char *str)
{
    Expects_not_null(str);

    return (strcmp(str, "&&") == 0 || strcmp(str, "||") == 0 || strcmp(str, ";;") == 0 ||
            strcmp(str, "<<") == 0 || strcmp(str, ">>") == 0 || strcmp(str, "<&") == 0 ||
            strcmp(str, ">&") == 0 || strcmp(str, "<>") == 0 || strcmp(str, "<<-") == 0 ||
            strcmp(str, ">|") == 0 || strcmp(str, "|") == 0 || strcmp(str, ";") == 0 ||
            strcmp(str, "&") == 0 || strcmp(str, "(") == 0 || strcmp(str, ")") == 0 ||
            strcmp(str, ">") == 0 || strcmp(str, "<") == 0);
}

token_type_t token_string_to_operator(const char *str)
{
    Expects_not_null(str);

    if (strcmp(str, "&&") == 0)
        return TOKEN_AND_IF;
    if (strcmp(str, "||") == 0)
        return TOKEN_OR_IF;
    if (strcmp(str, ";;") == 0)
        return TOKEN_DSEMI;
    if (strcmp(str, "<<") == 0)
        return TOKEN_DLESS;
    if (strcmp(str, ">>") == 0)
        return TOKEN_DGREAT;
    if (strcmp(str, "<&") == 0)
        return TOKEN_LESSAND;
    if (strcmp(str, ">&") == 0)
        return TOKEN_GREATAND;
    if (strcmp(str, "<>") == 0)
        return TOKEN_LESSGREAT;
    if (strcmp(str, "<<-") == 0)
        return TOKEN_DLESSDASH;
    if (strcmp(str, ">|") == 0)
        return TOKEN_CLOBBER;
    if (strcmp(str, "|") == 0)
        return TOKEN_PIPE;
    if (strcmp(str, ";") == 0)
        return TOKEN_SEMI;
    if (strcmp(str, "&") == 0)
        return TOKEN_AMPER;
    if (strcmp(str, "(") == 0)
        return TOKEN_LPAREN;
    if (strcmp(str, ")") == 0)
        return TOKEN_RPAREN;
    if (strcmp(str, ">") == 0)
        return TOKEN_GREATER;
    if (strcmp(str, "<") == 0)
        return TOKEN_LESS;

    return TOKEN_EOF;
}

/* ============================================================================
 * Part Lifecycle Functions
 * ============================================================================ */

part_t *part_clone(const part_t *other)
{
    Expects_not_null(other);

    part_t *new_part = (part_t *)xcalloc(1, sizeof(part_t));
    new_part->type = other->type;
    if (other->text != NULL)
        new_part->text = string_create_from(other->text);
    if (other->param_name != NULL)
        new_part->param_name = string_create_from(other->param_name);
    if (other->word != NULL)
        new_part->word = string_create_from(other->word);
    new_part->param_kind = other->param_kind;
    new_part->has_colon = other->has_colon;
    new_part->was_single_quoted = other->was_single_quoted;
    new_part->was_double_quoted = other->was_double_quoted;
    if (other->nested != NULL)
        new_part->nested = token_list_clone(other->nested);

    return new_part;
}


part_t *part_create_literal(const string_t *text)
{
    Expects_not_null(text);

    part_t *part = (part_t *)xcalloc(1, sizeof(part_t));

    part->type = PART_LITERAL;
    part->text = string_create_from(text);
    return part;
}

part_t *part_create_parameter(const string_t *param_name)
{
    Expects_not_null(param_name);

    part_t *part = (part_t *)xcalloc(1, sizeof(part_t));
    part->type = PART_PARAMETER;
    part->param_name = string_create_from(param_name);

    return part;
}

part_t *part_create_command_subst(const string_t *expr_text)
{
    Expects_not_null(expr_text);

    part_t *part = (part_t *)xcalloc(1, sizeof(part_t));
    part->type = PART_COMMAND_SUBST;
    part->text = string_create_from(expr_text);
    return part;
}

part_t *part_create_arithmetic(const string_t *expr_text)
{
    Expects_not_null(expr_text);

    part_t *part = (part_t *)xcalloc(1, sizeof(part_t));

    part->type = PART_ARITHMETIC;
    part->text = string_create_from(expr_text);
    return part;
}

part_t *part_create_tilde(const string_t *text)
{
    Expects_not_null(text);

    part_t *part = (part_t *)xcalloc(1, sizeof(part_t));
    part->type = PART_TILDE;
    part->text = string_create_from(text);
    return part;
}

void part_destroy(part_t **part)
{
    Expects_not_null(part);
    part_t *p = *part;
    Expects_not_null(p);

    if (p->word != NULL)
        string_destroy(&p->word);
    if (p->text != NULL)
        string_destroy(&p->text);
    if (p->param_name != NULL)
        string_destroy(&p->param_name);
    if (p->nested != NULL)
        token_list_destroy(&p->nested);

    xfree(p);
    *part = NULL;
}

/* ============================================================================
 * Part Accessors
 * ============================================================================ */

part_type_t part_get_type(const part_t *part)
{
    Expects_not_null(part);
    return part->type;
}

const string_t *part_get_text(const part_t *part)
{
    Expects_not_null(part);
    return part->text;
}

const string_t *part_get_param_name(const part_t *part)
{
    Expects_not_null(part);
    return part->param_name;
}

param_subtype_t part_get_param_kind(const part_t *part)
{
    Expects_not_null(part);
    return part->param_kind;
}

const string_t *part_get_word(const part_t *part)
{
    Expects_not_null(part);
    return part->word;
}

token_list_t *part_get_nested(const part_t *part)
{
    Expects_not_null(part);
    return part->nested;
}

bool part_was_single_quoted(const part_t *part)
{
    Expects_not_null(part);
    return part->was_single_quoted;
}

bool part_was_double_quoted(const part_t *part)
{
    Expects_not_null(part);
    return part->was_double_quoted;
}

void part_set_quoted(part_t *part, bool single_quoted, bool double_quoted)
{
    Expects_not_null(part);
    part->was_single_quoted = single_quoted;
    part->was_double_quoted = double_quoted;
}

/* ============================================================================
 * Part Utility Functions
 * ============================================================================ */

const char *part_type_to_string(part_type_t type)
{
    switch (type)
    {
    case PART_LITERAL:
        return "LITERAL";
    case PART_PARAMETER:
        return "PARAMETER";
    case PART_COMMAND_SUBST:
        return "COMMAND_SUBST";
    case PART_ARITHMETIC:
        return "ARITHMETIC";
    case PART_TILDE:
        return "TILDE";
    default:
        return "UNKNOWN";
    }
}

static char c0ctl[32][4] = {
    "NUL", "SOH", "STX", "ETX", "EOT", "ENQ", "ACK", "BEL", "BS", "HT", "LF", "VT",
    "FF", "CR", "SO", "SI", "DLE", "DC1", "DC2", "DC3", "DC4", "NAK", "SYN", "ETB",
    "CAN", "EM", "SUB", "ESC"
};

static void string_append_escaped_string(string_t *str, const string_t *text)
{
    Expects_not_null(str);
    Expects_not_null(text);

    for (int i = 0; i < string_length(text); i++)
    {
        char c = string_at(text, i);
        switch (c)
        {
        case '\n':
            string_append_cstr(str, "\\n");
            break;
        case '\t':
            string_append_cstr(str, "\\t");
            break;
        case '\r':
            string_append_cstr(str, "\\r");
            break;
        case '\b':
            string_append_cstr(str, "\\b");
            break;
        case '\a':
            string_append_cstr(str, "\\a");
            break;
        case '\f':
            string_append_cstr(str, "\\f");
            break;
        case '\\':
            string_append_cstr(str, "\\\\");
            break;
        default:
            /* char may be signed: bytes of multi-byte characters are >= 0x80
             * and must not be treated as (negative) control codes. */
            if ((unsigned char)c < ' ')
            {
                string_append_char(str, '<');
                string_append_cstr(str, c0ctl[(unsigned char)c]);
                string_append_char(str, '>');
            }
            else
                string_append_char(str, c);
            break;
        }
    }
}

string_t *part_to_string(const part_t *part)
{
    Expects_not_null(part);

    string_t *result = string_create();
    string_append_cstr(result, part_type_to_string(part->type));
    string_append_cstr(result, "(");

    switch (part->type)
    {
    case PART_LITERAL:
    case PART_TILDE:
        if (part->text != NULL)
        {
            string_append_cstr(result, "\"");
            string_append_escaped_string(result, part->text);
            string_append_cstr(result, "\"");
        }
        break;
    case PART_PARAMETER:
        if (part->param_name != NULL)
        {
            string_append_cstr(result, "${");
            string_append_escaped_string(result, part->param_name);
            string_append_cstr(result, "}");
        }
        break;
    case PART_COMMAND_SUBST:
        string_append_cstr(result, "$(");
        if (part->text != NULL)
        {
            string_append_escaped_string(result, part->text);
        }
        string_append_cstr(result, ")");
        break;
    case PART_ARITHMETIC:
        string_append_cstr(result, "$((");
        if (part->text != NULL)
        {
            string_append_escaped_string(result, part->text);
        }
        string_append_cstr(result, "))");
        break;
    }

    string_append_cstr(result, ")");
    return result;
}

/* ============================================================================
 * Part List Functions
 * ============================================================================ */

part_list_t *part_list_create(void)
{
    part_list_t *list = (part_list_t *)xcalloc(1, sizeof(part_list_t));

    list->parts = (part_t **)xcalloc(INITIAL_LIST_CAPACITY, sizeof(part_t *));
    list->size = 0;
    list->capacity = INITIAL_LIST_CAPACITY;

    return list;
}

void part_list_destroy(part_list_t **list)
{
    Expects_not_null(list);
    part_list_t *l = *list;
    Expects_not_null(l);
    Expects_not_null(l->parts);

    for (int i = 0; i < l->size; i++)
    {
        part_destroy(&l->parts[i]);
    }

    xfree(l->parts);
    l->parts = NULL;
    xfree(l);
    l = NULL;
    *list = NULL;
}

int part_list_append(part_list_t *list, part_t *part)
{
    Expects_not_null(list);
    Expects_not_null(part);

    if (list->size >= list->capacity)
    {
        int new_capacity = list->capacity * 2;
        part_t **new_parts = (part_t **)xrealloc(list->parts, new_capacity * sizeof(part_t *));
        list->parts = new_parts;
        list->capacity = new_capacity;
    }

    list->parts[list->size] = part;
    list->size++;
    return 0;
}

int part_list_size(const part_list_t *list)
{
    Expects_not_null(list);
    return list->size;
}

part_t *part_list_get(const part_list_t *list, int index)
{
    Expects_not_null(list);
    Expects_not_null(list->parts);
    Expects_lt(index, list->size);

    return list->parts[index];
}

int part_list_remove(part_list_t *list, int index)
{
    Expects_not_null(list);
    Expects_not_null(list->parts);
    Expects_lt(index, list->size);

    part_destroy(&list->parts[index]);
    // Shift remaining parts down
    for (int i = index; i < list->size - 1; i++)
    {
        list->parts[i] = list->parts[i + 1];
    }

    list->size--;
    return 0;
}

void part_list_reinitialize(part_list_t *list)
{
    Expects_not_null(list);

    // Destroy all existing parts
    for (int i = 0; i < list->size; i++)
    {
        part_destroy(&list->parts[i]);
    }

    // Free the old backing array
    xfree(list->parts);
    list->parts = NULL;

    // Allocate a fresh array with initial capacity
    list->parts = (part_t **)xcalloc(INITIAL_LIST_CAPACITY, sizeof(part_t *));
    list->size = 0;
    list->capacity = INITIAL_LIST_CAPACITY;
}

/* ============================================================================
 * Token List Functions
 * ============================================================================ */

token_list_t *token_list_create(void)
{
    token_list_t *list = (token_list_t *)xcalloc(1, sizeof(token_list_t));
    list->tokens = (token_t **)xcalloc(INITIAL_LIST_CAPACITY, sizeof(token_t *));
    list->size = 0;
    list->capacity = INITIAL_LIST_CAPACITY;

    return list;
}

token_list_t *token_list_clone(const token_list_t *other)
{
    Expects_not_null(other);

    token_list_t *new_list = token_list_create();
    for (int i = 0; i < other->size; i++)
    {
        token_t *cloned_token = token_clone(other->tokens[i]);
        token_list_append(new_list, cloned_token);
    }
    return new_list;
}

void token_list_destroy(token_list_t **list)
{
    Expects_not_null(list);
    token_list_t *l = *list;
    Expects_not_null(l);
    Expects_not_null(l->tokens);

    for (int i = 0; i < l->size; i++)
    {
        token_destroy(&l->tokens[i]);
    }

    xfree(l->tokens);
    l->tokens = NULL;
    xfree(l);
    l = NULL;
    *list = NULL;
}

// List takes ownership of the token.
int token_list_append(token_list_t *list, token_t *token)
{
    Expects_not_null(list);
    Expects_not_null(token);

    if (list->size >= list->capacity)
    {
        int new_capacity = list->capacity * 2;
        token_t **new_tokens = (token_t **)xrealloc(list->tokens, new_capacity * sizeof(token_t *));
        list->tokens = new_tokens;
        list->capacity = new_capacity;
    }

    list->tokens[list->size++] = token;
    return 0;
}

int token_list_append_list_move(token_list_t *dest, token_list_t **src)
{
    Expects_not_null(dest);
    Expects_not_null(src);
    token_list_t *s = *src;
    Expects_not_null(s);

    if (s->size == 0)
    {
        token_list_destroy(src);
        return 0;
    }

    /* Ensure dest has enough capacity */
    int needed_capacity = dest->size + s->size;
    if (token_list_ensure_capacity(dest, needed_capacity) != 0)
        return -1;

    /* Transfer all token pointers from src to dest */
    for (int i = 0; i < s->size; i++)
    {
        dest->tokens[dest->size++] = s->tokens[i];
    }

    /* Release src tokens without destroying them (ownership transferred) */
    token_list_release_tokens(s);

    /* Destroy the now-empty src list structure */
    token_list_destroy(src);

    return 0;
}

int token_list_size(const token_list_t *list)
{
    Expects_not_null(list);

    return list->size;
}

const token_t *token_list_get(const token_list_t *list, int index)
{
    Expects_not_null(list);
    Expects_not_null(list->tokens);
    Expects_ge(index, 0);
    Expects_lt(index, list->size);

    return list->tokens[index];
}

int token_list_remove(token_list_t *list, int index)
{
    Expects_not_null(list);
    Expects_not_null(list->tokens);
    Expects_lt(index, list->size);

    token_destroy(&list->tokens[index]);

    // Shift remaining tokens down
    for (int i = index; i < list->size - 1; i++)
    {
        list->tokens[i] = list->tokens[i + 1];
    }

    list->size--;
    return 0;
}

const token_t *token_list_get_last(const token_list_t *list)
{
    Expects_not_null(list);
    Expects_not_null(list->tokens);
    Expects_gt(list->size, 0);

    return list->tokens[list->size - 1];
}

/* This function can only change tokens to types that don't require payloads. */
int token_list_set_token_type(token_list_t *list, int index, token_type_t type)
{
    Expects_not_null(list);
    Expects_ge(index, 0);
    Expects_lt(index, list->size);
    Expects_not_null(list->tokens);
    Expects_not_null(list->tokens[index]);

    token_t *token = list->tokens[index];
    /* Some token types require payloads, so we error if this is a token that requires a payload. */
    if (type == TOKEN_ASSIGNMENT_WORD || type == TOKEN_IO_LOCATION || type == TOKEN_IO_NUMBER ||
        type == TOKEN_REDIRECT || type == TOKEN_END_OF_HEREDOC || type == TOKEN_WORD)
    {
        return -1;
    }

    if (token->parts != NULL)
    {
        part_list_destroy(&token->parts);
        token->parts = NULL;
    }

    token_set_type(token, type);
    return 0;
}

int token_list_set_io_number(token_list_t *list, int index, int io_number)
{
    Expects_not_null(list);
    Expects_ge(io_number, 0);
    Expects_ge(index, 0);
    Expects_lt(index, list->size);
    Expects_not_null(list->tokens);
    Expects_not_null(list->tokens[index]);

    token_t *token = list->tokens[index];

    /* Convert to TOKEN_IO_NUMBER and set the value */
    token_set_type(token, TOKEN_IO_NUMBER);
    token_set_io_number(token, io_number);

    return 0;
}

void token_list_clear(token_list_t *list)
{
    Expects_not_null(list);

    // Destroy all existing tokens
    for (int i = 0; i < list->size; i++)
    {
        token_destroy(&list->tokens[i]);
    }

    // Free the old backing array
    xfree(list->tokens);
    list->tokens = NULL;

    // Allocate a fresh array with initial capacity
    list->tokens = (token_t **)xcalloc(INITIAL_LIST_CAPACITY, sizeof(token_t *));
    list->size = 0;
    list->capacity = INITIAL_LIST_CAPACITY;
}

void token_list_release_tokens(token_list_t *list)
{
    Expects_not_null(list);

    // Clear all token pointers without destroying them
    for (int i = 0; i < list->size; i++)
    {
        list->tokens[i] = NULL;
    }
    list->size = 0;
}

token_t **token_list_release(token_list_t *list, int *out_size)
{
    Expects_not_null(list);

    if (list->size == 0)
    {
        if (out_size)
            *out_size = 0;
        return NULL;
    }

    token_t **tokens = list->tokens;
    if (out_size)
        *out_size = list->size;

    // Reset the list to empty state
    list->tokens = (token_t **)xcalloc(INITIAL_LIST_CAPACITY, sizeof(token_t *));
    list->size = 0;
    list->capacity = INITIAL_LIST_CAPACITY;

    return tokens;
}

int token_list_ensure_capacity(token_list_t *list, int needed_capacity)
{
    Expects_not_null(list);

    if (needed_capacity <= list->capacity)
        return 0;

    // Grow capacity to at least needed_capacity
    int new_capacity = list->capacity;
    while (new_capacity < needed_capacity)
    {
        // Check for overflow before doubling
        // We can safely double if capacity <= INT_MAX/2
        if (new_capacity <= INT_MAX / 2)
        {
            new_capacity *= 2;
        }
        else
        {
            // Can't double, try to allocate exactly what's needed
            if (needed_capacity > INT_MAX)
                return -1;
            new_capacity = needed_capacity;
            break;
        }
    }

    token_t **new_tokens = (token_t **)xrealloc(list->tokens, new_capacity * sizeof(token_t *));
    if (new_tokens == NULL)
        return -1;

    list->tokens = new_tokens;
    list->capacity = new_capacity;
    return 0;
}

int token_list_insert_range(token_list_t *list, int index, token_t **tokens, int count)
{
    Expects_not_null(list);
    Expects_not_null(tokens);
    Expects_le(index, list->size);

    if (count <= 0)
        return 0;

    // Ensure we have enough capacity
    int needed_capacity = list->size + count;
    if (token_list_ensure_capacity(list, needed_capacity) != 0)
        return -1;

    // Shift existing tokens to make room
    for (int i = list->size - 1; i >= index; i--)
    {
        list->tokens[i + count] = list->tokens[i];
    }

    // Insert the new tokens
    for (int i = 0; i < count; i++)
    {
        list->tokens[index + i] = tokens[i];
    }
    list->size += count;

    return 0;
}

string_t *token_list_to_string(const token_list_t *list, int indent_level)
{
    Expects_not_null(list);

    string_t *result = string_create();
    for (int s = 0; s < indent_level; s++)
        string_append_cstr(result, "  ");
    string_append_cstr(result, "TokenList[\n");
    for (int i = 0; i < list->size; i++)
    {
        for (int s = 0; s < indent_level + 1; s++)
            string_append_cstr(result, "  ");
        string_t *token_str = token_to_string(list->tokens[i]);
        string_append(result, token_str);
        string_destroy(&token_str);
        if (i + 1 < list->size)
            string_append_cstr(result, ",\n");
        else
            string_append_cstr(result, "\n");
    }

    for (int s = 0; s < indent_level; s++)
        string_append_cstr(result, "  ");
    string_append_cstr(result, "]");
    return result;
}
