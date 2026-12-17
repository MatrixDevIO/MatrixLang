/* ============================================================
 * src/main.c —— 命令行入口与交互式 REPL
 * ============================================================ */
#include "mx.h"

#include <stdlib.h>
#include <string.h>
#include <time.h>
#if defined(_WIN32)
#include <io.h>
#endif

#define MX_VERSION "0.2.0"

#if defined(_WIN32)
double mx_monotonic_sec(void);
#else
#include <unistd.h>
static double mx_monotonic_sec(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}
#endif

static void print_usage(FILE *out) {
    fprintf(out,
        "MatrixLang %s - a multi-paradigm (scripting + functional) language\n"
        "\n"
        "Usage:\n"
        "  mx run <file.mx> [args...]   run a program\n"
        "  mx <file.mx> [args...]       run a program\n"
        "  mx compile <file.mx> [-o out.exe]   package a script into a standalone exe\n"
        "  mx repl                      start the interactive REPL\n"
        "  mx check <file.mx>           parse only, report syntax errors\n"
        "  mx profile <file.mx>         run and report phase timings\n"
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

/* ---------------------- 编译打包（mx compile） ----------------------
 *
 * 把 foo.mx 打包成一个独立可执行文件，思路：
 *   1. 读取脚本源码 -> 转义为 C 字符串字面量；
 *   2. 生成一个临时 C 文件（stub），内含：
 *        - 内嵌脚本的字节数组
 *        - 一个 main()：创建解释器、调用 mx_run_source 运行内嵌脚本
 *   3. 调用本机 C 编译器（cl / gcc / clang），把 stub + 解释器核心源码
 *      （src/value.c src/lexer.c src/parser.c src/interp.c src/builtins.c src/module.c）
 *      一起编译成最终 exe。注意：用 stub 提供的 main()，不链接 src/main.c，
 *      避免重复定义 main。
 *
 * 解释器核心源码路径是相对于「当前 mx 可执行文件所在目录」推导的，
 * 这样无论在仓库根目录还是 build/ 下运行都能找到源码。
 */

/* 在 .c 文件中安全输出一个字节（0..255）到 StrBuf，保证 C 字符串字面量合法 */
static void sb_putc_escaped(StrBuf *sb, unsigned char c) {
    switch (c) {
        case '\\': sb_puts(sb, "\\\\"); break;
        case '"':  sb_puts(sb, "\\\""); break;
        case '\n': sb_puts(sb, "\\n");  break;
        case '\r': sb_puts(sb, "\\r");  break;
        case '\t': sb_puts(sb, "\\t");  break;
        default:
            if (c < 0x20 || c >= 0x7f) {
                sb_printf(sb, "\\%03o", (unsigned)c);
            } else {
                sb_putc(sb, (char)c);
            }
    }
}

/* 把脚本源码写成 C 字符串字面量内容（不含外层引号） */
static void sb_escape_script(StrBuf *sb, const char *source) {
    for (const char *p = source; *p; p++) {
        sb_putc_escaped(sb, (unsigned char)*p);
    }
}

/* 推导解释器核心源码所在目录（include/mx.h 的父目录的兄弟 src/） */
static int derive_source_dir(const char *self_path, char *out, size_t out_size) {
    char exe_path[1024];
    const char *path = self_path;

    /* argv[0] 可能是裸名（如 "mx"）、相对名或符号链接，无法可靠推导
     * 源码树位置。优先使用 OS 提供的进程真实可执行文件路径。 */
    if (mx_exe_path(exe_path, sizeof(exe_path))) {
        path = exe_path;
    }

    /* path 形如 .../build/mx.exe 或 .../mx.exe */
    const char *slash = strrchr(path, '/');
    const char *backslash = strrchr(path, '\\');
    const char *base = slash > backslash ? slash : backslash;
    size_t dir_len = base ? (size_t)(base - path) : 0;

    /* 若位于 build/ 下，则源码在上一级 src/；否则直接用当前目录 src/ */
    int in_build = 0;
    if (dir_len >= 5) {
        /* 取最后一段目录名（不含分隔符） */
        const char *seg_start = path + dir_len - 1;
        while (seg_start > path && *(seg_start - 1) != '/' && *(seg_start - 1) != '\\') {
            seg_start--;
        }
        size_t seg_len = dir_len - (size_t)(seg_start - path);
        if (seg_len == 5 && strncmp(seg_start, "build", 5) == 0) {
            in_build = 1;
        }
    }

    if (in_build) {
        /* out = <dir>/.. */
        if (dir_len + 4 > out_size) return 0;
        memcpy(out, path, dir_len);
        out[dir_len] = '\0';
        strncat(out, "/..", out_size - strlen(out) - 1);
    } else {
        if (dir_len + 1 > out_size) return 0;
        memcpy(out, path, dir_len);
        out[dir_len] = '\0';
    }
    return 1;
}

/* 探测可用的 C 编译器：优先 cl（MSVC），其次 gcc，再次 clang */
static const char *detect_cc(void) {
#if defined(_WIN32)
    /* MSVC 命令行环境里 cl.exe 一般都在 PATH 中（即便是普通终端，
     * VS Installer 也会把它注册进环境）。用 where 探测一次。 */
    FILE *probe = _popen("where cl 2>nul", "r");
    if (probe) {
        char buf[256];
        int found = 0;
        while (fgets(buf, sizeof(buf), probe)) { found = 1; break; }
        _pclose(probe);
        if (found) return "cl";
    }
#endif
    return "gcc";
}

/* 若未设置 INCLUDE/LIB，则自动探测本机 MSVC + Windows SDK 并配置环境变量。
 * 逻辑与 build.ps1 一致（不依赖 vcvars64.bat，因为后者调用 reg.exe 会被沙箱拦截）。
 * 返回 1 表示环境可用（已存在或成功配置），0 表示探测失败。 */
#if defined(_WIN32)
static void env_append(char *buf, size_t cap, const char *part) {
    size_t len = strlen(buf);
    if (len >= cap) return;
    if (len > 0) { strncat(buf, ";", cap - len - 1); len++; }
    if (len < cap) strncat(buf, part, cap - len - 1);
}

static int path_is_dir(const char *path) {
    struct _finddata_t fdata;
    intptr_t h = _findfirst(path, &fdata);
    if (h == -1) return 0;
    _findclose(h);
    return 1;
}

/* 取目录下名字最大的子目录名（用于选 SDK 最高版本），写入 name（大小 name_cap）。
 * dir 形如 "C:\\...\\Include"，追加 "\\*" 枚举。 */
static int newest_subdir(const char *dir, char *name, size_t name_cap) {
    char pattern[1024];
    snprintf(pattern, sizeof(pattern), "%s\\*", dir);
    struct _finddata_t fdata;
    intptr_t h = _findfirst(pattern, &fdata);
    if (h == -1) return 0;
    char best[256];
    best[0] = '\0';
    do {
        if (!(fdata.attrib & _A_SUBDIR)) continue;
        if (strcmp(fdata.name, ".") == 0 || strcmp(fdata.name, "..") == 0) continue;
        if (strcmp(fdata.name, best) > 0) {
            snprintf(best, sizeof(best), "%s", fdata.name);
        }
    } while (_findnext(h, &fdata) == 0);
    _findclose(h);
    if (!best[0]) return 0;
    snprintf(name, name_cap, "%s", best);
    return 1;
}

static int ensure_msvc_env(void) {
    const char *inc = getenv("INCLUDE");
    const char *lib = getenv("LIB");
    if (inc && *inc && lib && *lib) return 1;  /* 调用方已配好环境 */

    /* 1. 找 cl.exe 的绝对路径 */
    char cl_path[1024] = {0};
    FILE *probe = _popen("where cl 2>nul", "r");
    if (probe) {
        if (fgets(cl_path, sizeof(cl_path), probe)) {
            size_t n = strlen(cl_path);
            while (n > 0 && (cl_path[n - 1] == '\n' || cl_path[n - 1] == '\r' || cl_path[n - 1] == ' ')) {
                cl_path[--n] = '\0';
            }
        }
        _pclose(probe);
    }
    if (!cl_path[0]) return 0;

    /* 2. 从 cl.exe 上溯三级得到 MSVC root：...\VC\Tools\MSVC\<ver>\bin\Hostx64\x64\cl.exe */
    char *p = strstr(cl_path, "\\VC\\Tools\\MSVC\\");
    if (!p) return 0;
    char sep = '\\';
    char *ver_end = strchr(p + strlen("\\VC\\Tools\\MSVC\\"), sep);
    if (!ver_end) return 0;
    *ver_end = '\0';
    char msvc_root[1024];
    snprintf(msvc_root, sizeof(msvc_root), "%s", cl_path);

    char msvc_inc[1024], msvc_lib[1024];
    snprintf(msvc_inc, sizeof(msvc_inc), "%s\\include", msvc_root);
    snprintf(msvc_lib, sizeof(msvc_lib), "%s\\lib\\x64", msvc_root);

    /* 3. 找 Windows SDK 10 根目录 + 最高版本 */
    const char *sdk_bases[] = {
        "C:\\Program Files (x86)\\Windows Kits\\10",
        "C:\\Program Files\\Windows Kits\\10",
        "D:\\Program Files (x86)\\Windows Kits\\10",
        "D:\\Program Files\\Windows Kits\\10"
    };
    char sdk_root[1024] = {0};
    char sdk_inc_base[1024] = {0}, sdk_lib_base[1024] = {0};
    for (int i = 0; i < 4; i++) {
        snprintf(sdk_inc_base, sizeof(sdk_inc_base), "%s\\Include", sdk_bases[i]);
        if (path_is_dir(sdk_inc_base)) {
            snprintf(sdk_root, sizeof(sdk_root), "%s", sdk_bases[i]);
            break;
        }
    }
    if (!sdk_root[0]) return 0;
    snprintf(sdk_inc_base, sizeof(sdk_inc_base), "%s\\Include", sdk_root);
    snprintf(sdk_lib_base, sizeof(sdk_lib_base), "%s\\Lib", sdk_root);

    char sdk_ver[256];
    if (!newest_subdir(sdk_inc_base, sdk_ver, sizeof(sdk_ver))) return 0;

    /* 4. 拼 INCLUDE / LIB */
    char include[4096] = {0}, libpath[4096] = {0};
    char tmp[1200];
    env_append(include, sizeof(include), msvc_inc);
    env_append(libpath, sizeof(libpath), msvc_lib);
    const char *inc_subs[] = {"um", "ucrt", "shared", "winrt"};
    for (int i = 0; i < 4; i++) {
        snprintf(tmp, sizeof(tmp), "%s\\%s\\%s", sdk_inc_base, sdk_ver, inc_subs[i]);
        env_append(include, sizeof(include), tmp);
    }
    snprintf(tmp, sizeof(tmp), "%s\\%s\\ucrt\\x64", sdk_lib_base, sdk_ver);
    env_append(libpath, sizeof(libpath), tmp);
    snprintf(tmp, sizeof(tmp), "%s\\%s\\um\\x64", sdk_lib_base, sdk_ver);
    env_append(libpath, sizeof(libpath), tmp);

    _putenv_s("INCLUDE", include);
    _putenv_s("LIB", libpath);
    return 1;
}
#endif

/* 运行一条 shell 命令并返回退出码 */
static int run_command(const char *cmd) {
#if defined(_WIN32)
    ensure_msvc_env();  /* 确保 cl 能找到标准头文件与库 */
#endif
    fprintf(stderr, "  $ %s\n", cmd);
    return system(cmd);
}

static int do_compile(int argc, char **argv) {
    if (argc < 3) {
        fprintf(stderr, "mx compile: expected a file\n");
        return 2;
    }
    const char *input = argv[2];

    /* 解析 [-o out.exe] */
    const char *output = NULL;
    for (int i = 3; i < argc; i++) {
        if (strcmp(argv[i], "-o") == 0 && i + 1 < argc) {
            output = argv[++i];
        }
    }

    /* 1. 读取脚本源码 */
    char *source = read_file(input);
    if (!source) {
        fprintf(stderr, "mx compile: cannot open %s\n", input);
        return 2;
    }

    /* 2. 先做一次语法检查，避免打包出错的脚本 */
    Program program;
    memset(&program, 0, sizeof(program));
    MxError err;
    memset(&err, 0, sizeof(err));
    err.value = mx_nil();
    if (mx_parse(source, input, &program, &err) != MX_OK) {
        char buffer[1024];
        mx_error_format(&err, input, buffer, sizeof(buffer));
        fprintf(stderr, "%s\n", buffer);
        return 1;
    }

    /* 3. 推导默认输出名：把 foo.mx -> foo.exe */
    char default_out[1024];
    if (!output) {
        const char *base = strrchr(input, '/');
        const char *bs = strrchr(input, '\\');
        base = base > bs ? base : bs;
        base = base ? base + 1 : input;
        snprintf(default_out, sizeof(default_out), "%.*s.exe",
                 (int)(strlen(base) - (strlen(base) > 3 ? 3 : 0)), base);
        output = default_out;
    }

    /* 4. 推导源码目录（用于找到 src/*.c 与 include/mx.h） */
    char src_root[1024];
    if (!derive_source_dir(argv[0], src_root, sizeof(src_root))) {
        fprintf(stderr, "mx compile: cannot derive source dir from %s\n", argv[0]);
        return 1;
    }

    /* 5. 生成 stub C 文件 */
    char stub_path[1100];
    snprintf(stub_path, sizeof(stub_path), "%s/.mx_compile_stub.c", src_root);

    StrBuf sb;
    sb_init(&sb);
    sb_puts(&sb, "/* Auto-generated by `mx compile`. Do not edit. */\n");
    sb_puts(&sb, "#include \"mx.h\"\n\n");
    sb_puts(&sb, "static const char embedded_script[] =\n    \"");
    sb_escape_script(&sb, source);
    sb_puts(&sb, "\";\n\n");
    sb_puts(&sb, "int main(int argc, char **argv) {\n");
    sb_puts(&sb, "    Interp *in = mx_interp_new();\n");
    sb_puts(&sb, "    in->root_dir = mx_strdup(\".\");\n");
    sb_puts(&sb, "    in->argv = argv; in->argc = argc;\n");
    sb_puts(&sb, "    Value result;\n");
    sb_puts(&sb, "    int st = mx_run_source(in, embedded_script, \"(embedded)\", &result);\n");
    sb_puts(&sb, "    if (st != MX_OK) {\n");
    sb_puts(&sb, "        char buffer[1024];\n");
    sb_puts(&sb, "        if (in->err.status == MX_ERR_THROW) {\n");
    sb_puts(&sb, "            StrBuf ms; sb_init(&ms);\n");
    sb_puts(&sb, "            mx_to_string(in->err.value, &ms);\n");
    sb_puts(&sb, "            fprintf(stderr, \"uncaught exception: %s\\n\", ms.data);\n");
    sb_puts(&sb, "            sb_free(&ms);\n");
    sb_puts(&sb, "        } else {\n");
    sb_puts(&sb, "            mx_error_format(&in->err, \"(embedded)\", buffer, sizeof(buffer));\n");
    sb_puts(&sb, "            fprintf(stderr, \"%s\\n\", buffer);\n");
    sb_puts(&sb, "        }\n");
    sb_puts(&sb, "        mx_interp_free(in);\n");
    sb_puts(&sb, "        mx_runtime_shutdown();\n");
    sb_puts(&sb, "        return 1;\n");
    sb_puts(&sb, "    }\n");
    sb_puts(&sb, "    mx_interp_free(in);\n");
    sb_puts(&sb, "    mx_runtime_shutdown();\n");
    sb_puts(&sb, "    return 0;\n");
    sb_puts(&sb, "}\n");

    FILE *f = fopen(stub_path, "wb");
    if (!f) {
        fprintf(stderr, "mx compile: cannot write stub %s\n", stub_path);
        sb_free(&sb);
        return 1;
    }
    fwrite(sb.data, 1, sb.len, f);
    fclose(f);
    sb_free(&sb);

    /* 6. 拼接编译命令 */
    const char *cc = detect_cc();
    char cmd[4096];

    /* 源码清单（不含 src/main.c，stub 已提供 main）；实际命令在下方按编译器拼接 */
    const char *core[] = {
        "src/value.c", "src/lexer.c", "src/parser.c",
        "src/interp.c", "src/builtins.c", "src/module.c", "src/syswin.c"
    };
    (void)core;

    if (strcmp(cc, "cl") == 0) {
        /* MSVC: cl /nologo /utf-8 /std:c11 /O2 /I include stub src/*.c /Fe:out.exe */
        snprintf(cmd, sizeof(cmd),
                 "cl /nologo /utf-8 /std:c11 /O2 /I \"%s\\include\" \"%s\" "
                 "\"%s\\src\\value.c\" \"%s\\src\\lexer.c\" \"%s\\src\\parser.c\" "
                 "\"%s\\src\\interp.c\" \"%s\\src\\builtins.c\" \"%s\\src\\module.c\" "
                 "\"%s\\src\\syswin.c\" "
                 "/Fe:\"%s\" /link /SUBSYSTEM:CONSOLE",
                 src_root, stub_path,
                 src_root, src_root, src_root,
                 src_root, src_root, src_root,
                 src_root, output);
    } else {
        /* GCC / Clang: cc -std=c11 -O2 -Iinclude stub src/*.c -o out.exe -lm */
        snprintf(cmd, sizeof(cmd),
                 "%s -std=c11 -O2 -Wall -I\"%s/include\" \"%s\" "
                 "\"%s/src/value.c\" \"%s/src/lexer.c\" \"%s/src/parser.c\" "
                 "\"%s/src/interp.c\" \"%s/src/builtins.c\" \"%s/src/module.c\" "
                 "\"%s/src/syswin.c\" "
                 "-o \"%s\" -lm",
                 cc, src_root, stub_path,
                 src_root, src_root, src_root,
                 src_root, src_root, src_root,
                 src_root, output);
    }

    fprintf(stderr, "mx compile: packaging %s -> %s (cc=%s)\n", input, output, cc);
    int rc = run_command(cmd);

    /* 7. 清理 stub 文件 */
    remove(stub_path);

    if (rc != 0) {
        fprintf(stderr, "mx compile: compilation failed (exit %d)\n", rc);
        return 1;
    }
    printf("mx compile: wrote %s\n", output);
    return 0;
}

/* ---------------------- 性能剖析（mx profile） ----------------------
 * 分阶段计时：源码读取、词法+语法解析、解释执行。
 * 同时采集 GC 快照，生成报告写入 stderr，并通过 profile_report() 供脚本读取。
 */
static int do_profile(int argc, char **argv) {
    if (argc < 3) {
        fprintf(stderr, "mx profile: expected a file\n");
        return 2;
    }
    const char *path = argv[2];

    double t0 = mx_monotonic_sec();
    char *code = read_file(path);
    if (!code) {
        fprintf(stderr, "mx profile: cannot open %s\n", path);
        return 2;
    }
    double t1 = mx_monotonic_sec();

    Interp *in = mx_interp_new();
    in->root_dir = mx_strdup(".");
    in->argv = argv;
    in->argc = argc;

    in->current_file = mx_strdup(path);
    Program program;
    memset(&program, 0, sizeof(program));
    MxError err;
    memset(&err, 0, sizeof(err));
    err.value = mx_nil();
    in->err.status = MX_OK;
    int st = mx_parse(code, path, &program, &err);
    double t2 = mx_monotonic_sec();
    if (st != MX_OK) {
        in->err = err;
        report_error(in, path);
        mx_interp_free(in);
        return 1;
    }

    Env *scope = env_new(in->globals);
    Stmt block;
    memset(&block, 0, sizeof(block));
    block.type = STMT_BLOCK;
    block.stmts = program.body;
    block.stmt_count = program.count;
    Value result;
    st = mx_exec_block(in, &block, scope, &result);
    double t3 = mx_monotonic_sec();

    GcStats gc = mx_gc_stats();
    unsigned long long alloc_calls = 0, malloc_calls = 0;
    mx_alloc_stats(&alloc_calls, &malloc_calls);
    char report[1024];
    snprintf(report, sizeof(report),
             "file: %s\n"
             "  read:    %.6f s\n"
             "  parse:   %.6f s\n"
             "  execute: %.6f s\n"
             "  total:   %.6f s\n"
             "  gc allocations: %ld, live: %ld, collected: %ld\n"
             "  arena: %llu allocs / %llu mallocs (%.2f allocs per malloc)\n",
             path, t1 - t0, t2 - t1, t3 - t2, t3 - t0,
             gc.allocations, gc.live, gc.collected,
             alloc_calls, malloc_calls,
             malloc_calls ? (double)alloc_calls / (double)malloc_calls : 0.0);
    mx_profile_set_report(report);
    fprintf(stderr, "mx profile:\n%s", report);

    if (st != MX_OK) report_error(in, path);
    mx_interp_free(in);
    return st == MX_OK ? 0 : 1;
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
    if (strcmp(command, "compile") == 0) {
        return do_compile(argc, argv);
    }
    if (strcmp(command, "profile") == 0) {
        return do_profile(argc, argv);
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
    in->argv = argv;
    in->argc = argc;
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
