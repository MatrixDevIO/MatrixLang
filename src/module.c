/* ============================================================
 * src/module.c —— 模块加载（import "path" as alias）
 * ============================================================ */
#include "mx.h"

#include <stdlib.h>
#include <string.h>

struct ModuleEntry {
    char *path;
    Value namespace;
    int loading;
    struct ModuleEntry *next;
};

static int file_exists(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    fclose(f);
    return 1;
}

static char *read_whole_file(const char *path) {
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

static char *join_path(const char *dir, const char *name) {
    size_t dl = strlen(dir);
    size_t nl = strlen(name);
    char *out = (char *)mx_alloc(dl + nl + 2);
    memcpy(out, dir, dl);
    size_t at = dl;
    if (dl > 0 && dir[dl - 1] != '/' && dir[dl - 1] != '\\') out[at++] = '/';
    memcpy(out + at, name, nl + 1);
    return out;
}

static char *dir_of(const char *path) {
    const char *slash = strrchr(path, '/');
    const char *back = strrchr(path, '\\');
    if (!slash || (back && back > slash)) slash = back;
    if (!slash) return mx_strdup(".");
    return mx_strndup(path, (size_t)(slash - path));
}

static char *resolve_module(Interp *in, const char *source, const char *from_file) {
    char *candidates[4];
    int count = 0;
    char *name = mx_strdup(source);
    size_t nl = strlen(name);
    if (nl < 3 || strcmp(name + nl - 3, ".mx") != 0) {
        char *with_ext = (char *)mx_alloc(nl + 4);
        memcpy(with_ext, name, nl);
        memcpy(with_ext + nl, ".mx", 4);
        name = with_ext;
    }

    if (from_file) {
        candidates[count++] = join_path(dir_of(from_file), name);
    }
    if (in->root_dir) {
        candidates[count++] = join_path(in->root_dir, name);
        candidates[count++] = join_path(join_path(in->root_dir, "lib"), name);
    }
    candidates[count++] = name;

    for (int i = 0; i < count; i++) {
        if (file_exists(candidates[i])) return candidates[i];
    }
    return NULL;
}

Value mx_load_module(Interp *in, const char *source, const char *from_file) {
    char *path = resolve_module(in, source, from_file);
    if (!path) {
        mx_error_set(in, MX_ERR_RUNTIME, 0, "Module not found: %s", source);
        return mx_nil();
    }

    for (ModuleEntry *m = in->modules; m; m = m->next) {
        if (strcmp(m->path, path) == 0) {
            if (m->loading) {
                mx_error_set(in, MX_ERR_RUNTIME, 0, "Circular import: %s", source);
                return mx_nil();
            }
            return m->namespace;
        }
    }

    char *code = read_whole_file(path);
    if (!code) {
        mx_error_set(in, MX_ERR_RUNTIME, 0, "Cannot read module: %s", source);
        return mx_nil();
    }

    ModuleEntry *entry = (ModuleEntry *)mx_calloc(1, sizeof(ModuleEntry));
    entry->path = path;
    entry->loading = 1;
    entry->namespace = mx_new_map();
    entry->next = in->modules;
    in->modules = entry;

    Program program;
    memset(&program, 0, sizeof(program));
    MxError err;
    memset(&err, 0, sizeof(err));
    err.value = mx_nil();
    int st = mx_parse(code, path, &program, &err);
    if (st != MX_OK) {
        in->err = err;
        in->err.status = MX_ERR_PARSE;
        return mx_nil();
    }

    Env *scope = env_new(in->globals);
    char *previous_file = in->current_file;
    in->current_file = path;

    Stmt block;
    memset(&block, 0, sizeof(block));
    block.type = STMT_BLOCK;
    block.stmts = program.body;
    block.stmt_count = program.count;

    Value result;
    st = mx_exec_block(in, &block, scope, &result);
    in->current_file = previous_file;
    if (st != MX_OK) return mx_nil();

    /* 收集模块顶层绑定作为命名空间 */
    for (int i = 0; i < scope->bucket_count; i++) {
        ScopeEntry *e = scope->buckets[i];
        while (e) {
            mx_map_set(entry->namespace, e->name, e->value);
            e = e->next;
        }
    }
    entry->loading = 0;
    return entry->namespace;
}

void mx_modules_free(Interp *in) {
    in->modules = NULL;
}
