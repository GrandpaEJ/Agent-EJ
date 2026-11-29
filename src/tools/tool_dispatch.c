#include "tools_internal.h"
#define _XOPEN_SOURCE 700
#include "tools.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <dirent.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include "agent.h"
#include "logger.h"
#include "metrics.h"
#include "formats.h"
#include "crypto.h"
int is_path_safe(const char* path) {
    const char* restrict_env = getenv("SANDBOX_RESTRICT");
    if (!restrict_env || strcmp(restrict_env, "1") != 0) {
        return 1;
    }
    char resolved[4096];
    if (!realpath(path, resolved)) {
        char parent[4096];
        snprintf(parent, sizeof(parent), "%s", path);
        char* last_slash = strrchr(parent, '/');
        if (last_slash) {
            *last_slash = '\0';
            if (!realpath(parent, resolved)) {
                return 0;
            }
        } else {
            return 1;
        }
    }
    char cwd[4096];
    if (!getcwd(cwd, sizeof(cwd))) return 0;
    size_t cwd_len = strlen(cwd);
    if (strncmp(resolved, cwd, cwd_len) == 0) {
        if (resolved[cwd_len] == '\0' || resolved[cwd_len] == '/') {
            return 1;
        }
    }
    return 0;
}

char* str_tolower(const char* s) {
    char* copy = strdup(s);
    if (!copy) return NULL;
    for (int i = 0; copy[i]; i++) {
        if (copy[i] >= 'A' && copy[i] <= 'Z') {
            copy[i] += 32;
        }
    }
    return copy;
}

int find_skill_file(const char* dir_path, const char* name, char* out_path, size_t out_len) {
    DIR* d = opendir(dir_path);
    if (!d) return 0;
    struct dirent* dir;
    int found_type = 0;
    while ((dir = readdir(d)) != NULL) {
        if (strcmp(dir->d_name, ".") == 0 || strcmp(dir->d_name, "..") == 0) {
            continue;
        }
        char path[1024];
        snprintf(path, sizeof(path), "%s/%s", dir_path, dir->d_name);
        struct stat st;
        if (stat(path, &st) == 0) {
            if (S_ISDIR(st.st_mode)) {
                int res = find_skill_file(path, name, out_path, out_len);
                if (res > 0) {
                    found_type = res;
                    break;
                }
            } else {
                char sh_name[256];
                char py_name[256];
                snprintf(sh_name, sizeof(sh_name), "%s.sh", name);
                snprintf(py_name, sizeof(py_name), "%s.py", name);
                if (strcmp(dir->d_name, sh_name) == 0) {
                    if (access(path, X_OK) == 0) {
                        snprintf(out_path, out_len, "%s", path);
                        found_type = 1;
                        break;
                    }
                } else if (strcmp(dir->d_name, py_name) == 0) {
                    if (access(path, F_OK) == 0) {
                        snprintf(out_path, out_len, "%s", path);
                        found_type = 2;
                        break;
                    }
                } else if (strcmp(dir->d_name, name) == 0) {
                    if (access(path, X_OK) == 0) {
                        snprintf(out_path, out_len, "%s", path);
                        found_type = 3;
                        break;
                    }
                }
            }
        }
    }
    closedir(d);
    return found_type;
}

static void load_skills_from_dir(const char* dir_path, cJSON* array) {
    DIR* d = opendir(dir_path);
    if (!d) return;
    struct dirent* dir;
    while ((dir = readdir(d)) != NULL) {
        if (strcmp(dir->d_name, ".") == 0 || strcmp(dir->d_name, "..") == 0) {
            continue;
        }
        char path[1024];
        snprintf(path, sizeof(path), "%s/%s", dir_path, dir->d_name);
        struct stat st;
        if (stat(path, &st) == 0) {
            if (S_ISDIR(st.st_mode)) {
                load_skills_from_dir(path, array);
            } else {
                size_t len = strlen(dir->d_name);
                if (len > 5 && strcmp(dir->d_name + len - 5, ".json") == 0) {
                    FILE* fp = fopen(path, "r");
                    if (fp) {
                        fseek(fp, 0, SEEK_END);
                        long sz = ftell(fp);
                        fseek(fp, 0, SEEK_SET);
                        char* buf = malloc(sz + 1);
                        if (buf) {
                            size_t n = fread(buf, 1, sz, fp);
                            buf[n] = '\0';
                            cJSON* skill_json = cJSON_Parse(buf);
                            if (skill_json) {
                                cJSON_AddItemToArray(array, skill_json);
                            }
                            free(buf);
                        }
                        fclose(fp);
                    }
                }
            }
        }
    }
    closedir(d);
}

cJSON* tools_get_definitions(void) {
    cJSON* array = cJSON_Parse(tools_schema_core());
    if (!array) return NULL;

    tools_append_extra(array);
    load_skills_from_dir("skills", array);
    return array;
}

int check_safety(const char* action) {
    if (!is_cli_mode) return 1;
    const char* safe = getenv("SAFE_MODE");
    if (safe && strcmp(safe, "0") == 0) return 1;
    
    printf("\n\033[1;31m[Safety Check]\033[0m Agent wants to: \033[1;37m%s\033[0m. Allow? [y/N]: ", action);
    fflush(stdout);
    
    char ans[16];
    if (fgets(ans, sizeof(ans), stdin)) {
        if (ans[0] == 'y' || ans[0] == 'Y') return 1;
    }
    return 0;
}

static char* tools_execute_unmetered(const char* name, cJSON* args) {
    char details[256];
    snprintf(details, sizeof(details), "tool: %s", name);
    log_info("tool_call", details);
    
    if (strcmp(name, "run_command") == 0) return execute_run_command(args);
    if (strcmp(name, "read_file") == 0) return execute_read_file(args);
    if (strcmp(name, "write_file") == 0) return execute_write_file(args);
    if (strcmp(name, "list_dir") == 0) return execute_list_dir(args);
    if (strcmp(name, "delete_file") == 0) return execute_delete_file(args);
    if (strcmp(name, "search_file") == 0) return execute_search_file(args);
    if (strcmp(name, "download_file") == 0) return execute_download_file(args);
    if (strcmp(name, "memorize") == 0) return execute_memorize(args);
    if (strcmp(name, "recall") == 0) return execute_recall(args);
    if (strcmp(name, "adb_install") == 0) return execute_adb_install(args);
    if (strcmp(name, "adb_shell") == 0) return execute_adb_shell(args);
    if (strcmp(name, "adb_devices") == 0) return execute_adb_devices(args);
    if (strcmp(name, "adb_push") == 0) return execute_adb_push(args);
    if (strcmp(name, "adb_pull") == 0) return execute_adb_pull(args);
    if (strcmp(name, "adb_uninstall") == 0) return execute_adb_uninstall(args);
    if (strcmp(name, "read_axml") == 0) return execute_read_axml(args);
    if (strcmp(name, "axml_assemble") == 0) return execute_axml_assemble(args);
    if (strcmp(name, "read_dex") == 0) return execute_read_dex(args);
    char *res = NULL;
    if (strcmp(name, "decode_apk") == 0) res = execute_decode_apk(args);
    else if (strcmp(name, "build_apk") == 0) res = execute_build_apk(args);
    else if (strcmp(name, "merge_apk") == 0 || strcmp(name, "antisplit") == 0) res = execute_merge_apk(args);
    else if (strcmp(name, "deobfuscate") == 0 || strcmp(name, "deobf") == 0) res = execute_deobfuscate(args);
    else if (strcmp(name, "analyze_apk") == 0) res = execute_analyze_apk(args);
    if (res) return res;
    if (strcmp(name, "disasm_dex") == 0) return execute_disasm_dex(args);
    if (strcmp(name, "dex_search") == 0) return execute_dex_search(args);
    if (strcmp(name, "smali_assemble") == 0) return execute_smali_assemble(args);
    if (strcmp(name, "repack_apk") == 0) return execute_repack_apk(args);
    if (strcmp(name, "resign_apk") == 0) return execute_resign_apk(args);
    if (strcmp(name, "zipalign") == 0) return execute_zipalign(args);
    if (strcmp(name, "smali_flow") == 0) return execute_smali_flow(args);
    if (strcmp(name, "arsc_encode") == 0) return execute_arsc_encode(args);
    if (strcmp(name, "arsc_info") == 0) return execute_arsc_info(args);
    if (strcmp(name, "arsc_compile") == 0) return execute_arsc_compile(args);
    if (strcmp(name, "sigkill") == 0 || strcmp(name, "signature_killer") == 0 ||
        strcmp(name, "sig_killer") == 0 || strcmp(name, "kill_signature") == 0)
        return execute_sigkill(args);

    char *ext = tools_execute_ext(name, args);
    if (ext) return ext;

    return execute_dynamic_skill(name, args);
}

char* tools_execute(const char* name, cJSON* args) {
    /* EJ_METRICS (non-empty, not "0") logs one resource line per call. */
    ej_metrics_scope scope;
    ej_metrics_scope_begin(&scope);
    char *out = tools_execute_unmetered(name, args);
    ej_metrics_delta d;
    ej_metrics_scope_end(&scope, &d);
    tools_log_tool_metrics(name, &d);
    return out;
}
