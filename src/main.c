/* ============================================================
 * src/main.c —— 命令行入口与交互式 REPL
 * ============================================================ */
#include "mx.h"

#include <stdlib.h>
#include <string.h>

#define MX_VERSION "0.1.0"

static void print_usage(FILE *out) {
    fprintf(out,
        "MatrixLang %s - a multi-paradigm (scripting + functional) language\n"
        "\n"
        "Usage:\n"
        "  mx run <file.mx> [args...]   run a program\n"
        "  mx <file.mx> [args...]       run a program\n"
        "  mx repl                      start the interactive REPL\n"
        "  mx check <file.mx>           parse only, report syntax errors\n"
        "  mx version                   print the version\n"
        "  mx help                      print this message\n",
        MX_VERSION);
}

static char *read_file(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (size < 0) {
        fclose(f);
        return NULL;
    }
    char *buffer = (char *)mx_alloc((size_t)size + 1);
    size_t read = fread(buffer, 1, (size_t)size, f);
    buffer[read] = '\0';
    fclose(f);
    return buffer;
}

int mx_run_file(Interp *in, const char *path, Value *out) {
    char *code = read_file(path);
    if (!code) {
        mx_error_set(in, MX_ERR_RUNTIME, 0, "Cannot open file: %s", path);
        return MX_ERR_RUNTIME;
    }
    in->current_file = mx_strdup(path);
    return mx_run_source(in, code, path, out);
}

static void report_error(Interp *in, const char *filename) {
    char buffer[1024];
    if (in->err.status == MX_ERR_THROW) {
        Value thrown = in->err.value;
        StrBuf sb;
        sb_init(&sb);
        mx_to_string(thrown, &sb);
        fprintf(stderr, "%s: uncaught exception: %s\n", filename ? filename : "mx", sb.data);
        return;
    }
    mx_error_format(&in->err, filename, buffer, sizeof(buffer));
    fprintf(stderr, "%s\n", buffer);
}

/* ---------------------- REPL ---------------------- */

static int is_incomplete(const MxError *err) {
    return strstr(err->message, "end of input") != NULL;
}

int mx_repl_run(Interp *in) {
    char line[4096];
    StrBuf buffer;
    sb_init(&buffer);
    int multiline = 0;

    printf("MatrixLang %s REPL - type .exit to quit, .help for commands\n", MX_VERSION);
    for (;;) {
        printf("%s", multiline ? "... " : "mx> ");
        fflush(stdout);
        if (!fgets(line, sizeof(line), stdin)) break;

        size_t n = strlen(line);
        while (n > 0 && (line[n - 1] == '\n' || line[n - 1] == '\r')) line[--n] = '\0';

        if (!multiline) {
            if (strcmp(line, ".exit") == 0 || strcmp(line, ".quit") == 0) break;
            if (strcmp(line, ".help") == 0) {
                printf("  .exit    leave the REPL\n"
                       "  .help    show this message\n"
                       "  .clear   discard the current input\n");
                continue;
            }
            if (strcmp(line, ".clear") == 0) {
                buffer.len = 0;
                buffer.data[0] = '\0';
                continue;
            }
        }

        sb_puts(&buffer, line);
        sb_puts(&buffer, "\n");

        Program program;
        memset(&program, 0, sizeof(program));
        MxError err;
        memset(&err, 0, sizeof(err));
        err.value = mx_nil();
        int st = mx_parse(buffer.data, "<repl>", &program, &err);
        if (st != MX_OK) {
            if (is_incomplete(&err)) {
                multiline = 1;
                continue;
            }
            in->err = err;
            report_error(in, "<repl>");
            buffer.len = 0;
            buffer.data[0] = '\0';
            multiline = 0;
            continue;
        }

        Env *scope = env_new(in->globals);
        Stmt block;
        memset(&block, 0, sizeof(block));
        block.type = STMT_BLOCK;
        block.stmts = program.body;
        block.stmt_count = program.count;
        Value result;
        st = mx_exec_block(in, &block, scope, &result);
        if (st != MX_OK) {
            report_error(in, "<repl>");
        } else if (result.type != VAL_NIL) {
            StrBuf sb;
            sb_init(&sb);
            mx_to_string(result, &sb);
            printf("%s\n", sb.data);
        }
        fflush(stdout);
        buffer.len = 0;
        buffer.data[0] = '\0';
        multiline = 0;
    }
    printf("bye\n");
    return 0;
}

/* ---------------------- 入口 ---------------------- */

int mx_cli_main(int argc, char **argv) {
    if (argc < 2) {
        print_usage(stdout);
        return 0;
    }

    const char *command = argv[1];

    if (strcmp(command, "help") == 0 || strcmp(command, "--help") == 0 ||
        strcmp(command, "-h") == 0) {
        print_usage(stdout);
        return 0;
    }
    if (strcmp(command, "version") == 0 || strcmp(command, "--version") == 0) {
        printf("matrixlang %s\n", MX_VERSION);
        return 0;
    }
    if (strcmp(command, "repl") == 0) {
        Interp *in = mx_interp_new();
        int rc = mx_repl_run(in);
        mx_interp_free(in);
        return rc;
    }
    if (strcmp(command, "check") == 0) {
        if (argc < 3) {
            fprintf(stderr, "mx check: expected a file\n");
            return 2;
        }
        char *code = read_file(argv[2]);
        if (!code) {
            fprintf(stderr, "mx check: cannot open %s\n", argv[2]);
            return 2;
        }
        Program program;
        memset(&program, 0, sizeof(program));
        MxError err;
        memset(&err, 0, sizeof(err));
        err.value = mx_nil();
        int st = mx_parse(code, argv[2], &program, &err);
        if (st != MX_OK) {
            char buffer[1024];
            mx_error_format(&err, argv[2], buffer, sizeof(buffer));
            fprintf(stderr, "%s\n", buffer);
            return 1;
        }
        printf("%s: syntax ok\n", argv[2]);
        return 0;
    }

    const char *path = NULL;
    if (strcmp(command, "run") == 0) {
        if (argc < 3) {
            fprintf(stderr, "mx run: expected a file\n");
            return 2;
        }
        path = argv[2];
    } else {
        path = command;
    }

    Interp *in = mx_interp_new();
    in->root_dir = mx_strdup(".");
    Value result;
    int st = mx_run_file(in, path, &result);
    if (st != MX_OK) {
        report_error(in, path);
        mx_interp_free(in);
        return 1;
    }
    mx_interp_free(in);
    return 0;
}

int main(int argc, char **argv) {
    int rc = mx_cli_main(argc, argv);
    mx_runtime_shutdown();
    return rc;
}
