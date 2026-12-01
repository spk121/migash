#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <stdlib.h>

#include "arithmetic.h"

#include "exec_frame_expander.h"
#include "logging.h"
#include "miga/string_t.h"
#include "miga/strlist.h"
#include "miga/xalloc.h"

// Ignore warning 4061: enumerator in switch of enum is not explicitly handled by a case label
#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable : 4061)
#endif

typedef struct {
    string_t *input;
    int pos;
    /* > 0 while parsing an operand whose value is not used (the unevaluated
     * side of && / ||, or the untaken branch of ?:). Assignments are then
     * not stored and division by zero is not an error, per POSIX. */
    int suppress_side_effects;
    /* How deeply parse_expression() is nested (parentheses and unary
     * operators recurse); limited so that the C stack does not overflow */
    int depth;
    miga_frame_t *frame;
} math_parser_t;

/* Shell arithmetic is done in signed long, wrapping around on overflow as
 * other shells do in practice. In C, signed overflow, shifting by a negative
 * or too large count, and LONG_MIN / -1 are undefined (the last one kills
 * the process with SIGFPE on x86), so they are spelled out here: sums,
 * differences and products in unsigned arithmetic, shift counts taken modulo
 * the width of long (1<<64 is 1 and 1<<-1 is LONG_MIN, as in dash and bash),
 * and LONG_MIN / -1 is LONG_MIN with remainder 0. */
#define MATH_LONG_BITS ((int)(sizeof(long) * CHAR_BIT))

static long math_add(long a, long b) { return (long)((unsigned long)a + (unsigned long)b); }
static long math_sub(long a, long b) { return (long)((unsigned long)a - (unsigned long)b); }
static long math_mul(long a, long b) { return (long)((unsigned long)a * (unsigned long)b); }
static long math_neg(long a) { return (long)(0UL - (unsigned long)a); }
static long math_shl(long a, long b)
{
    return (long)((unsigned long)a << ((unsigned long)b & (unsigned long)(MATH_LONG_BITS - 1)));
}
static long math_shr(long a, long b)
{
    /* >> of a negative value is an arithmetic shift with the compilers the
     * shell supports (implementation-defined, not undefined) */
    return a >> ((unsigned long)b & (unsigned long)(MATH_LONG_BITS - 1));
}
/* The divisor must not be 0 */
static long math_div(long a, long b) { return b == -1 ? math_neg(a) : a / b; }
static long math_mod(long a, long b) { return b == -1 ? 0 : a % b; }

/* Deeper nesting than any real expression needs */
#define MATH_MAX_DEPTH 1000

// Token types for arithmetic lexer
typedef enum {
    MATH_TOKEN_NUMBER,
    MATH_TOKEN_VARIABLE,
    MATH_TOKEN_LPAREN,
    MATH_TOKEN_RPAREN,
    MATH_TOKEN_PLUS,
    MATH_TOKEN_MINUS,
    MATH_TOKEN_MULTIPLY,
    MATH_TOKEN_DIVIDE,
    MATH_TOKEN_MODULO,
    MATH_TOKEN_BIT_NOT,
    MATH_TOKEN_LOGICAL_NOT,
    MATH_TOKEN_LEFT_SHIFT,
    MATH_TOKEN_RIGHT_SHIFT,
    MATH_TOKEN_LESS,
    MATH_TOKEN_GREATER,
    MATH_TOKEN_LESS_EQUAL,
    MATH_TOKEN_GREATER_EQUAL,
    MATH_TOKEN_EQUAL,
    MATH_TOKEN_NOT_EQUAL,
    MATH_TOKEN_BIT_AND,
    MATH_TOKEN_BIT_XOR,
    MATH_TOKEN_BIT_OR,
    MATH_TOKEN_LOGICAL_AND,
    MATH_TOKEN_LOGICAL_OR,
    MATH_TOKEN_QUESTION,
    MATH_TOKEN_COLON,
    MATH_TOKEN_ASSIGN,
    MATH_TOKEN_MULTIPLY_ASSIGN,
    MATH_TOKEN_DIVIDE_ASSIGN,
    MATH_TOKEN_MODULO_ASSIGN,
    MATH_TOKEN_PLUS_ASSIGN,
    MATH_TOKEN_MINUS_ASSIGN,
    MATH_TOKEN_LEFT_SHIFT_ASSIGN,
    MATH_TOKEN_RIGHT_SHIFT_ASSIGN,
    MATH_TOKEN_AND_ASSIGN,
    MATH_TOKEN_XOR_ASSIGN,
    MATH_TOKEN_OR_ASSIGN,
    MATH_TOKEN_COMMA,
    MATH_TOKEN_EOF
} math_token_type_t;

typedef struct {
    math_token_type_t type;
    long number;    // For MATH_TOKEN_NUMBER
    string_t *variable; // For MATH_TOKEN_VARIABLE (caller frees)
} math_token_t;

static bool is_alpha_or_underscore(char c) {
    return isalpha(c) || c == '_';
}

static bool is_alnum_or_underscore(char c) {
    return isalnum(c) || c == '_';
}

// Initialize parser
static void parser_init(math_parser_t *parser, miga_frame_t *frame, const string_t *input) {
    parser->input = string_create_from(input);
    parser->pos = 0;
    parser->suppress_side_effects = 0;
    parser->depth = 0;
    parser->frame = frame;
}

// Clean up parser resources
static void parser_cleanup(math_parser_t *parser) {
    if (parser && parser->input) {
        string_destroy(&parser->input);
        parser->input = NULL;
    }
}

// Skip whitespace
static void skip_whitespace(math_parser_t *parser) {
    while (parser->pos < string_length(parser->input) && isspace(string_at(parser->input, parser->pos))) {
        parser->pos++;
    }
}

// Get next token
static math_token_t get_token(math_parser_t *parser) {
    skip_whitespace(parser);
    math_token_t token = {0};

    if (string_length(parser->input) == parser->pos) {
        token.type = MATH_TOKEN_EOF;
        return token;
    }

    char c = string_at(parser->input, parser->pos);
    if (isdigit(c)) {
        // POSIX requires decimal, octal (0 prefix), and hexadecimal (0x/0X prefix)
        long value = 0;
        int len = string_length(parser->input);

        if (c == '0' && parser->pos + 1 < len) {
            char next = string_at(parser->input, parser->pos + 1);
            if (next == 'x' || next == 'X') {
                // Hexadecimal: 0x or 0X prefix
                parser->pos += 2;
                while (parser->pos < len) {
                    char h = string_at(parser->input, parser->pos);
                    if (h >= '0' && h <= '9') {
                        value = (long)((unsigned long)value * 16 + (unsigned long)(h - '0'));
                    } else if (h >= 'a' && h <= 'f') {
                        value = (long)((unsigned long)value * 16 + (unsigned long)(h - 'a' + 10));
                    } else if (h >= 'A' && h <= 'F') {
                        value = (long)((unsigned long)value * 16 + (unsigned long)(h - 'A' + 10));
                    } else {
                        break;
                    }
                    parser->pos++;
                }
            } else if (next >= '0' && next <= '7') {
                // Octal: leading 0
                parser->pos++;
                while (parser->pos < len) {
                    char o = string_at(parser->input, parser->pos);
                    if (o >= '0' && o <= '7') {
                        value = (long)((unsigned long)value * 8 + (unsigned long)(o - '0'));
                    } else {
                        break;
                    }
                    parser->pos++;
                }
            } else {
                // Just a single 0
                parser->pos++;
            }
        } else {
            // Decimal
            while (parser->pos < len) {
                char d = string_at(parser->input, parser->pos);
                if (d >= '0' && d <= '9') {
                    value = (long)((unsigned long)value * 10 + (unsigned long)(d - '0'));
                } else {
                    break;
                }
                parser->pos++;
            }
        }

        token.type = MATH_TOKEN_NUMBER;
        token.number = value;
        return token;
    }

    if (is_alpha_or_underscore(c))
    {
        int endpos = string_find_first_not_of_predicate_at(parser->input, is_alnum_or_underscore,
                                                           parser->pos);
        token.type = MATH_TOKEN_VARIABLE;
        token.variable = string_substring(parser->input, parser->pos, endpos); // token owns it
        parser->pos = endpos;
        return token;
    }

    parser->pos++;
    switch (c) {
        case '(': token.type = MATH_TOKEN_LPAREN; break;
        case ')': token.type = MATH_TOKEN_RPAREN; break;
        case '+':
            if (string_at(parser->input, parser->pos) == '=') {
                token.type = MATH_TOKEN_PLUS_ASSIGN;
                parser->pos++;
            } else {
                token.type = MATH_TOKEN_PLUS;
            }
            break;
        case '-':
            if (string_at(parser->input, parser->pos) == '=') {
                token.type = MATH_TOKEN_MINUS_ASSIGN;
                parser->pos++;
            } else {
                token.type = MATH_TOKEN_MINUS;
            }
            break;
        case '*':
            if (string_at(parser->input, parser->pos) == '=') {
                token.type = MATH_TOKEN_MULTIPLY_ASSIGN;
                parser->pos++;
            } else {
                token.type = MATH_TOKEN_MULTIPLY;
            }
            break;
        case '/':
            if (string_at(parser->input, parser->pos) == '=') {
                token.type = MATH_TOKEN_DIVIDE_ASSIGN;
                parser->pos++;
            } else {
                token.type = MATH_TOKEN_DIVIDE;
            }
            break;
        case '%':
            if (string_at(parser->input, parser->pos) == '=') {
                token.type = MATH_TOKEN_MODULO_ASSIGN;
                parser->pos++;
            } else {
                token.type = MATH_TOKEN_MODULO;
            }
            break;
        case '~': token.type = MATH_TOKEN_BIT_NOT; break;
        case '!':
            if (string_at(parser->input, parser->pos) == '=') {
                token.type = MATH_TOKEN_NOT_EQUAL;
                parser->pos++;
            } else {
                token.type = MATH_TOKEN_LOGICAL_NOT;
            }
            break;
        case '<':
            if (string_at(parser->input, parser->pos) == '<') {
                parser->pos++;
                if (string_at(parser->input, parser->pos) == '=') {
                    token.type = MATH_TOKEN_LEFT_SHIFT_ASSIGN;
                    parser->pos++;
                } else {
                    token.type = MATH_TOKEN_LEFT_SHIFT;
                }
            } else if (string_at(parser->input, parser->pos) == '=') {
                token.type = MATH_TOKEN_LESS_EQUAL;
                parser->pos++;
            } else {
                token.type = MATH_TOKEN_LESS;
            }
            break;
        case '>':
            if (string_at(parser->input, parser->pos) == '>') {
                parser->pos++;
                if (string_at(parser->input, parser->pos) == '=') {
                    token.type = MATH_TOKEN_RIGHT_SHIFT_ASSIGN;
                    parser->pos++;
                } else {
                    token.type = MATH_TOKEN_RIGHT_SHIFT;
                }
            } else if (string_at(parser->input, parser->pos) == '=') {
                token.type = MATH_TOKEN_GREATER_EQUAL;
                parser->pos++;
            } else {
                token.type = MATH_TOKEN_GREATER;
            }
            break;
        case '=':
            if (string_at(parser->input, parser->pos) == '=') {
                token.type = MATH_TOKEN_EQUAL;
                parser->pos++;
            } else {
                token.type = MATH_TOKEN_ASSIGN;
            }
            break;
        case '&':
            if (string_at(parser->input, parser->pos) == '&') {
                token.type = MATH_TOKEN_LOGICAL_AND;
                parser->pos++;
            } else if (string_at(parser->input, parser->pos) == '=') {
                token.type = MATH_TOKEN_AND_ASSIGN;
                parser->pos++;
            } else {
                token.type = MATH_TOKEN_BIT_AND;
            }
            break;
        case '^':
            if (string_at(parser->input, parser->pos) == '=') {
                token.type = MATH_TOKEN_XOR_ASSIGN;
                parser->pos++;
            } else {
                token.type = MATH_TOKEN_BIT_XOR;
            }
            break;
        case '|':
            if (string_at(parser->input, parser->pos) == '|') {
                token.type = MATH_TOKEN_LOGICAL_OR;
                parser->pos++;
            } else if (string_at(parser->input, parser->pos) == '=') {
                token.type = MATH_TOKEN_OR_ASSIGN;
                parser->pos++;
            } else {
                token.type = MATH_TOKEN_BIT_OR;
            }
            break;
        case '?': token.type = MATH_TOKEN_QUESTION; break;
        case ':': token.type = MATH_TOKEN_COLON; break;
        case ',': token.type = MATH_TOKEN_COMMA; break;
        default:
            token.type = MATH_TOKEN_EOF; // Invalid character
            break;
    }
    return token;
}

// Free token
static void free_token(math_token_t *token) {
    if (token->type == MATH_TOKEN_VARIABLE && token->variable) {
        xfree(token->variable);
    }
}

// Parse and evaluate expression
static ArithmeticResult parse_expression(math_parser_t *parser, int min_precedence);
static ArithmeticResult parse_primary(math_parser_t *parser);

// Helper to create error result
static ArithmeticResult make_error(const char *msg) {
    ArithmeticResult result = {0};
    result.failed = 1;
    result.error = string_create_from_cstr(msg);
    return result;
}

// Helper to create value result
static ArithmeticResult make_value(long value) {
    ArithmeticResult result = {0};
    result.value = value;
    result.failed = 0;
    return result;
}

// Get operator precedence (higher number = higher precedence)
static int get_precedence(math_token_type_t type) {
    switch (type) {
        case MATH_TOKEN_COMMA:
            return 1;
        case MATH_TOKEN_QUESTION:
            return 3;
        case MATH_TOKEN_LOGICAL_OR:
            return 4;
        case MATH_TOKEN_LOGICAL_AND:
            return 5;
        case MATH_TOKEN_BIT_OR:
            return 6;
        case MATH_TOKEN_BIT_XOR:
            return 7;
        case MATH_TOKEN_BIT_AND:
            return 8;
        case MATH_TOKEN_EQUAL:
        case MATH_TOKEN_NOT_EQUAL:
            return 9;
        case MATH_TOKEN_LESS:
        case MATH_TOKEN_GREATER:
        case MATH_TOKEN_LESS_EQUAL:
        case MATH_TOKEN_GREATER_EQUAL:
            return 10;
        case MATH_TOKEN_LEFT_SHIFT:
        case MATH_TOKEN_RIGHT_SHIFT:
            return 11;
        case MATH_TOKEN_PLUS:
        case MATH_TOKEN_MINUS:
            return 12;
        case MATH_TOKEN_MULTIPLY:
        case MATH_TOKEN_DIVIDE:
        case MATH_TOKEN_MODULO:
            return 13;
        default:
            // Return -1 for EOF and invalid tokens so they're caught by precedence check
            return -1;
    }
}

// Check if operator is right-associative
static bool is_right_associative(math_token_type_t type) {
    return type == MATH_TOKEN_QUESTION;
}

// Unified expression parser using precedence climbing
// Handles unary operators, binary operators, ternary operator, and comma operator
static ArithmeticResult parse_expression_impl(math_parser_t *parser, int min_precedence);

static ArithmeticResult parse_expression(math_parser_t *parser, int min_precedence) {
    if (parser->depth >= MATH_MAX_DEPTH)
        return make_error("expression nested too deeply");
    parser->depth++;
    ArithmeticResult result = parse_expression_impl(parser, min_precedence);
    parser->depth--;
    return result;
}

static ArithmeticResult parse_expression_impl(math_parser_t *parser, int min_precedence) {
    ArithmeticResult left;

    // Handle unary operators (prefix)
    int saved_pos = parser->pos;
    math_token_t token = get_token(parser);

    if (token.type == MATH_TOKEN_PLUS || token.type == MATH_TOKEN_MINUS ||
        token.type == MATH_TOKEN_BIT_NOT || token.type == MATH_TOKEN_LOGICAL_NOT) {
        math_token_type_t unary_op = token.type;
        free_token(&token);

        ArithmeticResult expr = parse_expression(parser, 14); // Unary has highest precedence
        if (expr.failed) return expr;

        switch (unary_op) {
            case MATH_TOKEN_PLUS:        /* No-op */ break;
            case MATH_TOKEN_MINUS:       expr.value = math_neg(expr.value); break;
            case MATH_TOKEN_BIT_NOT:     expr.value = ~expr.value; break;
            case MATH_TOKEN_LOGICAL_NOT: expr.value = !expr.value; break;
            default: break;
        }
        left = expr;
    } else {
        // Not a unary operator, rewind and parse primary
        parser->pos = saved_pos;
        free_token(&token);
        left = parse_primary(parser);
        if (left.failed) return left;
    }

    // Handle binary and ternary operators using precedence climbing
    while (1) {
        saved_pos = parser->pos;
        token = get_token(parser);
        int prec = get_precedence(token.type);

        if (prec < min_precedence) {
            parser->pos = saved_pos;
            free_token(&token);
            break;
        }

        math_token_type_t op = token.type;
        free_token(&token);

        // Special handling for comma operator
        if (op == MATH_TOKEN_COMMA) {
            int next_min_prec = is_right_associative(op) ? prec : prec + 1;
            ArithmeticResult right = parse_expression(parser, next_min_prec);
            if (right.failed) {
                arithmetic_result_free(&left);
                return right;
            }
            // Comma operator: evaluate both, the value is the right one
            arithmetic_result_free(&left);
            left = right;
            continue;
        }

        // Special handling for ternary operator
        if (op == MATH_TOKEN_QUESTION) {
            if (!left.value)
                parser->suppress_side_effects++;
            ArithmeticResult true_expr = parse_expression(parser, 0); // Allow comma in branches
            if (!left.value)
                parser->suppress_side_effects--;
            if (true_expr.failed) {
                arithmetic_result_free(&left);
                return true_expr;
            }

            token = get_token(parser);
            if (token.type != MATH_TOKEN_COLON) {
                free_token(&token);
                arithmetic_result_free(&left);
                arithmetic_result_free(&true_expr);
                return make_error("Expected ':' in ternary expression");
            }
            free_token(&token);

            if (left.value)
                parser->suppress_side_effects++;
            ArithmeticResult false_expr = parse_expression(parser, prec); // Right-associative
            if (left.value)
                parser->suppress_side_effects--;
            if (false_expr.failed) {
                arithmetic_result_free(&left);
                arithmetic_result_free(&true_expr);
                return false_expr;
            }

            ArithmeticResult result = left.value ? true_expr : false_expr;
            arithmetic_result_free(&left);
            arithmetic_result_free(left.value ? &false_expr : &true_expr);
            left = result;
            continue;
        }

        // Short-circuit evaluation for logical operators: the right operand
        // must still be parsed (to consume it), but it is not evaluated.
        bool short_circuit = (op == MATH_TOKEN_LOGICAL_OR && left.value) ||
                             (op == MATH_TOKEN_LOGICAL_AND && !left.value);
        if (short_circuit)
            parser->suppress_side_effects++;

        // Standard binary operators
        int next_min_prec = is_right_associative(op) ? prec : prec + 1;
        ArithmeticResult right = parse_expression(parser, next_min_prec);

        if (short_circuit)
            parser->suppress_side_effects--;

        if (right.failed) {
            arithmetic_result_free(&left);
            return right;
        }

        if (short_circuit) {
            // Result is the (normalised) left value; right is discarded.
            left.value = left.value ? 1 : 0;
            arithmetic_result_free(&right);
            continue;
        }

        // Apply the operator
        switch (op) {
            case MATH_TOKEN_MULTIPLY:
                left.value = math_mul(left.value, right.value);
                break;
            case MATH_TOKEN_DIVIDE:
                if (right.value == 0) {
                    if (parser->suppress_side_effects) {
                        left.value = 0;
                        break;
                    }
                    arithmetic_result_free(&left);
                    arithmetic_result_free(&right);
                    return make_error("Division by zero");
                }
                left.value = math_div(left.value, right.value);
                break;
            case MATH_TOKEN_MODULO:
                if (right.value == 0) {
                    if (parser->suppress_side_effects) {
                        left.value = 0;
                        break;
                    }
                    arithmetic_result_free(&left);
                    arithmetic_result_free(&right);
                    return make_error("Modulo by zero");
                }
                left.value = math_mod(left.value, right.value);
                break;
            case MATH_TOKEN_PLUS:
                left.value = math_add(left.value, right.value);
                break;
            case MATH_TOKEN_MINUS:
                left.value = math_sub(left.value, right.value);
                break;
            case MATH_TOKEN_LEFT_SHIFT:
                left.value = math_shl(left.value, right.value);
                break;
            case MATH_TOKEN_RIGHT_SHIFT:
                left.value = math_shr(left.value, right.value);
                break;
            case MATH_TOKEN_LESS:
                left.value = left.value < right.value;
                break;
            case MATH_TOKEN_GREATER:
                left.value = left.value > right.value;
                break;
            case MATH_TOKEN_LESS_EQUAL:
                left.value = left.value <= right.value;
                break;
            case MATH_TOKEN_GREATER_EQUAL:
                left.value = left.value >= right.value;
                break;
            case MATH_TOKEN_EQUAL:
                left.value = left.value == right.value;
                break;
            case MATH_TOKEN_NOT_EQUAL:
                left.value = left.value != right.value;
                break;
            case MATH_TOKEN_BIT_AND:
                left.value &= right.value;
                break;
            case MATH_TOKEN_BIT_XOR:
                left.value ^= right.value;
                break;
            case MATH_TOKEN_BIT_OR:
                left.value |= right.value;
                break;
            case MATH_TOKEN_LOGICAL_AND:
                left.value = left.value && right.value;
                break;
            case MATH_TOKEN_LOGICAL_OR:
                left.value = left.value || right.value;
                break;
            default:
                arithmetic_result_free(&left);
                arithmetic_result_free(&right);
                return make_error("Unknown binary operator");
        }

        arithmetic_result_free(&right);
    }
    return left;
}

// Primary (number, variable, parenthesized expression, assignment)
/* The value of a shell variable used in an expression: an unset or empty
 * variable is 0; otherwise the value must be an integer constant (decimal,
 * octal with a leading 0, or hexadecimal with 0x), optionally signed and
 * surrounded by blanks. Returns false for any other value. */
static bool variable_numeric_value(math_parser_t *parser, const string_t *name, long *out)
{
    *out = 0;
    if (!frame_has_variable(parser->frame, name))
        return true;
    string_t *value = frame_get_variable_value(parser->frame, name);
    const char *text = string_cstr(value);
    while (*text == ' ' || *text == '\t' || *text == '\n')
        text++;
    bool ok = true;
    if (*text != '\0')
    {
        char *end = NULL;
        errno = 0;
        *out = strtol(text, &end, 0);
        while (*end == ' ' || *end == '\t' || *end == '\n')
            end++;
        ok = end != text && *end == '\0' && errno == 0;
    }
    string_destroy(&value);
    return ok;
}

static ArithmeticResult parse_primary(math_parser_t *parser)
{
    math_token_t token = get_token(parser);

    if (token.type == MATH_TOKEN_NUMBER)
    {
        return make_value(token.number);
    }

    if (token.type == MATH_TOKEN_VARIABLE)
    {
        // Peek ahead to see if an assignment operator follows
        int saved_pos = parser->pos;
        math_token_t next_token = get_token(parser);
        parser->pos = saved_pos;
        free_token(&next_token);

        // If not followed by assignment operator, treat as variable read
        if (next_token.type != MATH_TOKEN_ASSIGN && next_token.type != MATH_TOKEN_MULTIPLY_ASSIGN &&
            next_token.type != MATH_TOKEN_DIVIDE_ASSIGN &&
            next_token.type != MATH_TOKEN_MODULO_ASSIGN &&
            next_token.type != MATH_TOKEN_PLUS_ASSIGN &&
            next_token.type != MATH_TOKEN_MINUS_ASSIGN &&
            next_token.type != MATH_TOKEN_LEFT_SHIFT_ASSIGN &&
            next_token.type != MATH_TOKEN_RIGHT_SHIFT_ASSIGN &&
            next_token.type != MATH_TOKEN_AND_ASSIGN && next_token.type != MATH_TOKEN_XOR_ASSIGN &&
            next_token.type != MATH_TOKEN_OR_ASSIGN)
        {
            // Variable read
            long num = 0;
            bool ok = variable_numeric_value(parser, token.variable, &num);
            free_token(&token);
            if (!ok)
                return make_error("variable value is not a number");
            return make_value(num);
        }

        // Assignment: save variable name, then consume the operator
        string_t *var_name = token.variable;
        token.variable = NULL; // detach so free_token won't destroy it

        math_token_t op_token = get_token(parser);
        math_token_type_t assign_type = op_token.type;
        free_token(&op_token);

        /* The value is an assignment expression: everything but the comma
         * operator (x = 1, y = 2 is two assignments) */
        ArithmeticResult right = parse_expression(parser, 2);
        if (right.failed)
        {
            string_destroy(&var_name);
            return right;
        }

        long value = right.value;
        long var_num = 0;
        if (assign_type != MATH_TOKEN_ASSIGN && !variable_numeric_value(parser, var_name, &var_num))
        {
            string_destroy(&var_name);
            arithmetic_result_free(&right);
            return make_error("variable value is not a number");
        }

        switch (assign_type)
        {
        case MATH_TOKEN_MULTIPLY_ASSIGN:
            value = math_mul(var_num, value);
            break;
        case MATH_TOKEN_DIVIDE_ASSIGN:
            if (value == 0 && parser->suppress_side_effects)
                break;
            if (value == 0)
            {
                string_destroy(&var_name);
                arithmetic_result_free(&right);
                return make_error("Division by zero in assignment");
            }
            value = math_div(var_num, value);
            break;
        case MATH_TOKEN_MODULO_ASSIGN:
            if (value == 0 && parser->suppress_side_effects)
                break;
            if (value == 0)
            {
                string_destroy(&var_name);
                arithmetic_result_free(&right);
                return make_error("Modulo by zero in assignment");
            }
            value = math_mod(var_num, value);
            break;
        case MATH_TOKEN_PLUS_ASSIGN:
            value = math_add(var_num, value);
            break;
        case MATH_TOKEN_MINUS_ASSIGN:
            value = math_sub(var_num, value);
            break;
        case MATH_TOKEN_LEFT_SHIFT_ASSIGN:
            value = math_shl(var_num, value);
            break;
        case MATH_TOKEN_RIGHT_SHIFT_ASSIGN:
            value = math_shr(var_num, value);
            break;
        case MATH_TOKEN_AND_ASSIGN:
            value = var_num & value;
            break;
        case MATH_TOKEN_XOR_ASSIGN:
            value = var_num ^ value;
            break;
        case MATH_TOKEN_OR_ASSIGN:
            value = var_num | value;
            break;
        default:
            break; // MATH_TOKEN_ASSIGN uses right.value directly
        }

        // Update variable in the frame (unless this operand is not evaluated)
        if (!parser->suppress_side_effects)
        {
            string_t *value_str = string_from_long(value);
            frame_set_variable(parser->frame, var_name, value_str);
            string_destroy(&value_str);
        }
        string_destroy(&var_name);

        return make_value(value);
    }

    if (token.type == MATH_TOKEN_LPAREN)
    {
        ArithmeticResult expr = parse_expression(parser, 0);
        if (expr.failed)
            return expr;

        token = get_token(parser);
        if (token.type != MATH_TOKEN_RPAREN)
        {
            arithmetic_result_free(&expr);
            free_token(&token);
            return make_error("Expected ')'");
        }
        return expr;
    }

    free_token(&token);
    return make_error("Expected number, variable, or '('");
}

/**
 * Expand the text inside $(( )) before it is parsed as arithmetic.
 *
 * POSIX (2.6.4) says the expression is treated as if it were in double quotes:
 * parameter expansion, command substitution and quote removal are performed,
 * but no field splitting or pathname expansion. Operators such as '<', '&',
 * '|' and '(' are plain characters of the expression, not shell operators, so
 * the text must not be re-lexed as shell input. The here-document expander
 * implements exactly these rules for raw text.
 */
static string_t *arithmetic_expand_expression(miga_frame_t *frame, const string_t *expr_text)
{
    return expand_heredoc(frame, expr_text, false);
}

// Evaluate arithmetic expression
ArithmeticResult arithmetic_evaluate(miga_frame_t *frame, const string_t *expression) {
    // Validate inputs
    if (!frame) {
        return make_error("Execution frame is NULL");
    }
    if (!expression) {
        return make_error("Expression is NULL");
    }

    // Step 1-4: Perform full recursive expansion
    string_t *expanded_str = arithmetic_expand_expression(frame, expression);
    if (!expanded_str) {
        return make_error("Failed to expand arithmetic expression");
    }

    // Check if expansion produced an empty string
    if (string_length(expanded_str) == 0) {
        string_destroy(&expanded_str);
        return make_value(0);
    }

    // Step 5: Parse and evaluate the fully expanded expression
    math_parser_t parser;
    parser_init(&parser, frame, expanded_str);
    ArithmeticResult result = parse_expression(&parser, 0); // Start with minimum precedence

    // Check for trailing tokens
    math_token_t token = get_token(&parser);
    if (token.type != MATH_TOKEN_EOF && !result.failed) {
        arithmetic_result_free(&result);
        result = make_error("Unexpected tokens after expression");
    }
    free_token(&token);

    // Clean up parser and expanded string
    parser_cleanup(&parser);
    string_destroy(&expanded_str);
    return result;
}

// Free ArithmeticResult
void arithmetic_result_free(ArithmeticResult *result) {
    if (!result) {
        return;
    }
    if (result->error) {
        string_destroy(&result->error);
        result->error = NULL;
    }
    result->failed = 0;
}

#ifdef _MSC_VER
#pragma warning(pop)
#endif
