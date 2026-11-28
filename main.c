#include <assert.h>
#include <ctype.h>
#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdbool.h>
#include <string.h>

#include <dlfcn.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>

// TODO: Consider using arenas for allocation

#ifndef KEEP_FILES
#define KEEP_FILES 0
#endif

#define EXIT_ERR_ARGS 1
#define EXIT_ERR_FILE 2
#define EXIT_ERR_PARSE 3
#define EXIT_ERR_COMPILE 4
#define EXIT_ERR_LOADSO 5

#define ERROR(fmt, ...) fprintf(stderr, fmt, ##__VA_ARGS__)
#define PARSE_ERROR(fmt, ...)                                 \
    lex_print_diagnostic();                                   \
    ERROR("PARSING ERROR: %d " fmt, __LINE__, ##__VA_ARGS__); \
    exit(EXIT_ERR_PARSE);
#define PANIC(fmt, ...)                                                   \
    do                                                                    \
    {                                                                     \
        ERROR("PANIC: %s():%d: " fmt, __func__, __LINE__, ##__VA_ARGS__); \
        abort();                                                          \
    } while (0);

typedef int(bool_func_t)(int* inputs);

int* bits_from_int(int num, int n_bits)
{
    int* bits = malloc(sizeof(*bits) * n_bits);
    for (int i = 0; i < n_bits; i++)
    {
        bits[i] = (num >> (n_bits - 1 - i)) & 1;
    }

    return bits;
}

typedef struct {
    size_t len;
    size_t capacity;
    char* chars;
} ChrVec;

ChrVec chrvec_new()
{
    ChrVec vec = {
        .len = 0,
        .capacity = 10,
        .chars = NULL,
    };
    vec.chars = malloc(vec.capacity);
    assert(vec.chars != NULL && "Buy more RAM");
    vec.chars[0] = '\0';

    return vec;
}

void chrvec_extend(ChrVec* vec, size_t amount)
{
    vec->capacity += amount;
    vec->capacity = ceil((float)vec->capacity * 1.5);
    vec->chars = realloc(vec->chars, vec->capacity);
    assert(vec->chars != NULL && "Buy more RAM");
}

void chrvec_append(ChrVec* vec, char c)
{
    if (vec->len + 1 >= vec->capacity)
    {
        chrvec_extend(vec, 1);
    }

    vec->chars[vec->len++] = c;
    vec->chars[vec->len] = '\0';
}

void chrvec_cat(ChrVec* vec, const char* str)
{
    int len = strlen(str);
    if (vec->len + len >= vec->capacity)
    {
        chrvec_extend(vec, len + 1);
    }
    memcpy(vec->chars + vec->len, str, len);
    vec->len += len;
    vec->chars[vec->len + 1] = '\0';
}

bool chrvec_contains(ChrVec* vec, char needle)
{
    for (size_t i = 0; i < vec->len; i++)
    {
        if (vec->chars[i] == needle)
        {
            return true;
        }
    }
    return false;
}

char chrvec_get(ChrVec* vec, long idx)
{
    size_t index = idx;

    if (idx < 0L)
    {
        index = vec->len + idx;
    }

    if (index >= vec->len)
    {
        PANIC("index %ld out of bounds [0,%zu]\n", idx, vec->len);
    }

    return vec->chars[index];
}

void chrvec_print(ChrVec* vec)
{
    printf("[");
    for (size_t i = 0; i < vec->len; i++)
    {
        printf("'%c'", vec->chars[i]);
        if (i < vec->len - 1) printf(", ");
    }
    printf("]\n");
}

void chrvec_free(ChrVec* vec)
{
    free(vec->chars);
}

typedef struct {
    size_t len;
    size_t capacity;
    char** strings;
} StrVec;

StrVec strvec_new()
{
    StrVec vec = {
        .len = 0,
        .capacity = 10,
    };
    vec.strings = malloc(sizeof(char*) * vec.capacity);
    assert(vec.strings != NULL && "Buy more RAM");

    return vec;
}

void strvec_append(StrVec* vec, const char* str)
{
    if (vec->len >= vec->capacity)
    {
        vec->capacity *= 1.5;
        vec->strings = realloc(vec->strings, vec->capacity * sizeof(char*));
        assert(vec->strings != NULL && "Buy more RAM");
    }
    size_t len = strlen(str);
    vec->strings[vec->len] = strndup(str, len);
    vec->len++;
}

void strvec_print(StrVec* vec)
{
    printf("[");
    for (size_t i = 0; i < vec->len; i++)
    {
        printf("\"%s\"", vec->strings[i]);
        if (i < vec->len - 1) printf(", ");
    }
    printf("]\n");
}

void strvec_free(StrVec* vec)
{
    for (size_t i = 0; i < vec->len; i++)
    {
        free(vec->strings[i]);
    }
    free(vec->strings);
}

typedef struct {
    char* filename;
    char* bytes;
    size_t len;
    size_t cur;
} FileBuf;

FileBuf fbuf_new(const char* filename, char* bytes, size_t len)
{
    FileBuf fbuf;

    fbuf.filename = strdup(filename);
    fbuf.bytes = bytes;
    fbuf.len = len;
    fbuf.cur = 0;

    return fbuf;
}

void fbuf_free(FileBuf* fbuf)
{
    free(fbuf->filename);
    free(fbuf->bytes);
}

void fbuf_rseek(FileBuf* fbuf, long amount)
{
    long idx = fbuf->cur + amount;
    if (idx < 0 || idx >= (long)fbuf->len)
    {
        PANIC("index %ld out of bounds [0,%zu]\n", idx, fbuf->len);
    }
    fbuf->cur += amount;
}

char fbuf_getc(FileBuf* fbuf, long idx)
{
    if (idx < 0 || idx >= (long)fbuf->len)
    {
        PANIC("index %ld out of bounds [0,%zu]\n", idx, fbuf->len);
    }
    return fbuf->bytes[idx];
}

char fbuf_nextc(FileBuf* fbuf)
{
    if (fbuf->cur >= fbuf->len)
    {
        return EOF;
    }

    return fbuf->bytes[fbuf->cur++];
}

char fbuf_peekc(FileBuf* fbuf)
{
    if (fbuf->cur >= fbuf->len)
    {
        return EOF;
    }

    return fbuf->bytes[fbuf->cur];
}

typedef struct {
    size_t lineno;
    size_t colno;
} Location;

typedef struct {
    FileBuf* fbuf;
    Location loc;
} Lexer;

Lexer g_lex = { 0 };

void lex_init(FileBuf* fbuf)
{
    g_lex.fbuf = fbuf;
    g_lex.loc = (Location) {
        .lineno = 1,
        .colno = 0,
    };
}

void lex_print_diagnostic(void)
{
    char* fmt = "%s:%zu:%zu:\n    ";
    int fmt_len = strlen(fmt) + 1;
    char* str = malloc(fmt_len);
    int len = snprintf(str, fmt_len, fmt, g_lex.fbuf->filename,
        g_lex.loc.lineno, g_lex.loc.colno);
    len++;
    str = realloc(str, len);
    snprintf(str, len, fmt, g_lex.fbuf->filename, g_lex.loc.lineno,
        g_lex.loc.colno);
    printf("%s", str);
    free(str);

    char c;
    size_t line_start = 0L;
    if (g_lex.fbuf->cur > 0L)
    {
        line_start = g_lex.fbuf->cur;
        while (line_start > 0)
        {
            c = fbuf_getc(g_lex.fbuf, line_start);
            if (c == '\n') break;
            line_start--;
        }
    }
    size_t line_end = line_start;
    while ((c = fbuf_getc(g_lex.fbuf, line_end)) != '\n' &&
        line_end < g_lex.fbuf->len)
    {
        putchar(c);
        line_end++;
    }

    printf("\n");
    for (size_t i = 0; i < (g_lex.loc.colno - 1 + 4); i++)
    {
        putchar(' ');
    }
    putchar('^');
    putchar('\n');
}

char lex_skip_char(void)
{
    char c = fbuf_nextc(g_lex.fbuf);
    if (c == '\n')
    {
        while (c == '\n')
        {
            g_lex.loc.lineno++;
            g_lex.loc.colno = 0;
            c = fbuf_nextc(g_lex.fbuf);
        }
        fbuf_rseek(g_lex.fbuf, -1);
    }

    if (c == '#')
    {
        while (fbuf_peekc(g_lex.fbuf) != '\n')
        {
            fbuf_nextc(g_lex.fbuf);
        }
        c = lex_skip_char();
    }
    else
    {
        g_lex.loc.colno++;
    }
    return c;
}

char lex_expect_char(char expected)
{
    char c = lex_skip_char();
    if (c != expected)
    {
        PARSE_ERROR("expected '%c' got '%c' (%d) instead\n", expected, c, c);
    }

    return c;
}

char lex_expect_alpha(void)
{
    char c = lex_skip_char();
    if (!isalpha(c))
    {
        PARSE_ERROR("expected [a-zA-Z] got '%c' (%d) instead\n", c, c);
    }

    return c;
}

char lex_expect_alnum(void)
{
    char c = lex_skip_char();
    if (!isalnum(c))
    {
        PARSE_ERROR("expected [a-zA-Z0-9] got '%c' (%d) instead\n", c, c);
    }

    return c;
}

char lex_peek_char(void)
{
    char c = fbuf_peekc(g_lex.fbuf);
    while (c == '\n' || c == '#')
    {
        c = lex_skip_char();
    }
    return c;
}

void lex_skip_space(void)
{
    while (isspace(lex_peek_char()))
        lex_skip_char();
}

void lex_seekto(char target)
{
    char c;
    while ((c = lex_peek_char()) != target)
    {
        lex_skip_char();
    }
}

typedef enum {
    INPUTS,
    OUTPUTS,
    END,
} ParserState;

typedef struct {
    ChrVec inputs;
    StrVec outputs;
    StrVec expressions;
    ParserState state;
} Parser;

Parser g_parser = { 0 };

void parser_init(void)
{
    g_parser.inputs = chrvec_new();
    g_parser.outputs = strvec_new();
    g_parser.expressions = strvec_new();
    g_parser.state = INPUTS;
}

void parser_free(void)
{
    chrvec_free(&g_parser.inputs);
    strvec_free(&g_parser.outputs);
    strvec_free(&g_parser.expressions);
}

void parse_inputs(void)
{
    bool stop = false;
    while (!stop)
    {
        char input = lex_expect_alpha();
        if (chrvec_contains(&g_parser.inputs, input))
        {
            PARSE_ERROR("duplicate variable %c\n", input);
        }
        chrvec_append(&g_parser.inputs, input);
        char c = lex_peek_char();
        switch (c)
        {
        case ';':
            lex_skip_char();
            g_parser.state = OUTPUTS;
            stop = true;
            break;
        case ',':
            lex_skip_char();
            c = lex_peek_char();
            if (c == ' ')
            {
                lex_skip_char();
            }
            break;
        default:
            PARSE_ERROR("expected ',' or ';' got '%c'\n", c);
        }
    }
    lex_skip_space();
}

void parse_expression(ChrVec* c_expr)
{
    bool stop = false;
    while (!stop)
    {
        lex_skip_space();
        char c = lex_peek_char();
        printf("'%c' (%d)\n", c, c);
        printf("c_expr: \"%s\"\n", c_expr->chars);
        if (isalpha(c) || c == '!')
        {
            lex_skip_char();
            chrvec_append(c_expr, c);
            char nextc = lex_peek_char();
            if (isalpha(c) && (nextc == '!' || isalpha(nextc)))
            {
                chrvec_cat(c_expr, " && ");
            }
        }
        else if (c == '(')
        {
            lex_skip_char();
            chrvec_append(c_expr, c);
            parse_expression(c_expr);
        }
        else if (c == ')')
        {
            lex_skip_char();
            chrvec_append(c_expr, c);
            stop = true;
        }
        else if (c == '+')
        {
            lex_skip_char();
            chrvec_cat(c_expr, " || ");
        }
        else if (c == ';' || c == EOF)
        {
            if (c == ';') lex_skip_char();
            stop = true;
        }
        else
        {
            PARSE_ERROR("expected expression got '%c'\n", c);
        }
    }
}

void parse_outputs(void)
{
    bool stop = false;
    while (!stop)
    {
        printf("outputs: ");
        strvec_print(&g_parser.outputs);
        if (lex_peek_char() == EOF)
        {
            g_parser.state = END;
            stop = true;
            continue;
        }

        ChrVec tokbuf = chrvec_new();

        char c = lex_expect_alpha();
        chrvec_append(&tokbuf, c);
        printf("first char: %c\n", c);

        while (true)
        {
            c = lex_peek_char();
            printf("first peeked char: %c\n", c);
            if (isalnum(c) || c == '_')
            {
                lex_skip_char();
                chrvec_append(&tokbuf, c);
            }
            else if (c == ' ')
            {
                lex_skip_char();
            }
            else if (c == '=')
            {
                printf("tokbuf: ");
                chrvec_print(&tokbuf);
                strvec_append(&g_parser.outputs, tokbuf.chars);
                lex_skip_char();
                ChrVec c_expr = chrvec_new();
                parse_expression(&c_expr);
                strvec_append(&g_parser.expressions, c_expr.chars);
                chrvec_free(&c_expr);
                break;
            }
            else
            {
                PARSE_ERROR(
                    "expected [a-zA-Z0-9], '=' or ' ' got '%c' (%d) instead\n",
                    c, c);
            }
        }
        chrvec_free(&tokbuf);
    }
}

// TODO: Fix lexing and parsing to reduce branching and allow for sorrounding with parentheses
// the current sub-expression when needed (see ANDs added automatically when two variables
// are unpacked from same token (eg. `ab` -> `a && b` should be `(a && b)` instead))
void parse_expr_file(FileBuf* fbuf)
{
    bool stop = false;
    while (!stop)
    {
        switch (g_parser.state)
        {
        case INPUTS:
            printf("parsing inputs:\n");
            parse_inputs();
            chrvec_print(&g_parser.inputs);
            break;
        case OUTPUTS:
            printf("parsing outputs:\n");
            parse_outputs();
            break;
        case END:
            stop = true;
        }
    }
}

void read_expr_file(FILE* file, FileBuf* fbuf)
{
    ChrVec bytes = chrvec_new();

    size_t size = 0;
    char c;
    while ((c = fgetc(file)) != EOF)
    {
        chrvec_append(&bytes, c);
        size++;
    }

    fbuf->bytes = bytes.chars;
    fbuf->len = size;
    if (fbuf->len == 0)
    {
        ERROR("file '%s' is empty\n", fbuf->filename);
        exit(EXIT_ERR_FILE);
    }
}

typedef struct {
    char* expr_filename;
    FILE* expr_file;
} Args;

void parse_args(int argc, char** argv, Args* out_args)
{
    if (argc > 2)
    {
        ERROR("usage: %s [expr_file]\n", argv[0]);
        exit(EXIT_ERR_ARGS);
    }

    FILE* expr_file = stdin;
    char* filename = "stdin";

    if (argc == 2)
    {
        filename = argv[1];
        expr_file = fopen(filename, "r");
    }

    if (expr_file == NULL)
    {
        perror("fopen");
        exit(EXIT_ERR_FILE);
    }

    out_args->expr_filename = filename;
    out_args->expr_file = expr_file;
}

void generate_c_file(StrVec* func_names)
{
    FILE* funcs_file = fopen("funcs.c", "w");

    if (funcs_file == NULL)
    {
        perror("fopen");
        exit(EXIT_ERR_FILE);
    }

    fprintf(funcs_file, "#include <stddef.h>\n");
    fprintf(funcs_file, "\n");

    for (size_t i = 0; i < g_parser.expressions.len; i++)
    {
        ChrVec func = chrvec_new();
        chrvec_extend(&func, 128);

        sprintf(func.chars, "f%zu", i);

        strvec_append(func_names, func.chars);

        fprintf(funcs_file, "int %s(int* inputs) {\n", func.chars);
        for (size_t j = 0; j < g_parser.inputs.len; j++)
        {
            fprintf(funcs_file, "    int %c = inputs[%zu];\n",
                g_parser.inputs.chars[j], j);
        }
        fprintf(funcs_file, "    return %s;\n}\n",
            g_parser.expressions.strings[i]);
        fprintf(funcs_file, "\n");

        chrvec_free(&func);
    }
    fclose(funcs_file);
}

void compile_c_to_so()
{
    // TODO: Compile functions all in memory using `gcc - -o -` and mmap to load the output into an executable memory page

    pid_t child = fork();
    if (child == -1)
    {
        perror("fork");
        exit(EXIT_ERR_COMPILE);
    }
    if (child == 0)
    {
        int err = execlp("gcc",
            "gcc", //
            //"-Wall",
            "-o", //
            "funcs.so", //
            "funcs.c", //
            "-shared", //
            NULL //
        );
        if (err == -1)
        {
            perror("execlp");
        }
        exit(EXIT_ERR_COMPILE);
    }
    int err = waitpid(child, NULL, 0);
    if (err == -1)
    {
        perror("wait");
        exit(EXIT_ERR_COMPILE);
    }
#if !defined(KEEP_FILES) || KEEP_FILES == 0
    unlink("./funcs.c");
#endif
}

void load_funcs_from_so(StrVec* func_names, bool_func_t** funcs)
{
    void* handle = dlopen("./funcs.so", RTLD_NOW);
    if (handle == NULL)
    {
        ERROR("dlopen failed: %s\n", dlerror());
        exit(EXIT_ERR_LOADSO);
    }

    for (size_t i = 0; i < func_names->len; i++)
    {
        funcs[i] = dlsym(handle, func_names->strings[i]);
        if (funcs[i] == NULL)
        {
            ERROR("error when loading function %s: %s\n",
                func_names->strings[i], dlerror());
            exit(EXIT_ERR_LOADSO);
        }
    }
#if !defined(KEEP_FILES) || KEEP_FILES == 0
    unlink("./funcs.so");
#endif
}

void generate_truth_table(const ChrVec* inputs, const StrVec* outputs,
    bool_func_t** funcs)
{
    // print header
    for (size_t i = 0; i < inputs->len; i++)
    {
        printf("%c ", inputs->chars[i]);
    }
    printf("|");
    for (size_t i = 0; i < outputs->len; i++)
    {
        printf(" %s", outputs->strings[i]);
    }
    printf("\n");

    // print values
    for (size_t i = 0; i < pow(2, inputs->len); i++)
    {
        int* bits = bits_from_int(i, inputs->len);
        for (size_t j = 0; j < inputs->len; j++)
        {
            printf("%d ", bits[j]);
        }
        printf("|");
        for (size_t j = 0; j < outputs->len; j++)
        {
            printf(" %d ", (funcs[j])(bits));
        }
        printf("\n");
        free(bits);
    }
}

int main(int argc, char** argv)
{
    Args args = { 0 };
    FileBuf fbuf;
    StrVec func_names;
    bool_func_t** funcs;

    // TODO: DON'T exit() in functions, handle errors outside

    parse_args(argc, argv, &args);

    fbuf = fbuf_new(args.expr_filename, NULL, 0);
    read_expr_file(args.expr_file, &fbuf);

    lex_init(&fbuf);
    parser_init();
    parse_expr_file(&fbuf);
    fbuf_free(&fbuf);

    func_names = strvec_new();
    generate_c_file(&func_names);
    compile_c_to_so();

    funcs = malloc(func_names.len * sizeof(*funcs));
    load_funcs_from_so(&func_names, funcs);
    generate_truth_table(&g_parser.inputs, &g_parser.outputs, funcs);
    free(funcs);
    strvec_free(&func_names);

    parser_free();

    return 0;
}
