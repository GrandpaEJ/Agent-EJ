#ifndef TOOLS_INTERNAL_H
#define TOOLS_INTERNAL_H

#include "cJSON.h"
#include "metrics.h"

char* execute_memorize(cJSON* args);
char* execute_recall(cJSON* args);
char* execute_read_file(cJSON* args);
char* execute_write_file(cJSON* args);
char* execute_list_dir(cJSON* args);
char* execute_delete_file(cJSON* args);
char* execute_search_file(cJSON* args);
char* execute_dynamic_skill(const char* name, cJSON* args);
char* execute_run_command(cJSON* args);
char* execute_download_file(cJSON* args);
char* execute_adb_install(cJSON* args);
char* execute_adb_shell(cJSON* args);
char* execute_adb_devices(cJSON* args);
char* execute_adb_push(cJSON* args);
char* execute_adb_pull(cJSON* args);
char* execute_adb_uninstall(cJSON* args);
char* execute_read_axml(cJSON* args);
char* execute_axml_assemble(cJSON* args);
char* execute_decode_apk(cJSON* args);
char* execute_build_apk(cJSON* args);
char* execute_merge_apk(cJSON* args);
char* execute_deobfuscate(cJSON* args);
char* execute_analyze_apk(cJSON* args);
char* execute_disasm_dex(cJSON* args);
char* execute_dex_search(cJSON* args);
char* execute_smali_assemble(cJSON* args);
char* execute_repack_apk(cJSON* args);
char* execute_resign_apk(cJSON* args);
char* execute_read_dex(cJSON* args);
char* execute_smali_flow(cJSON* args);
char* execute_zipalign(cJSON* args);
char* execute_arsc_encode(cJSON* args);
char* execute_arsc_info(cJSON* args);
char* execute_arsc_compile(cJSON* args);
char* execute_sigkill(cJSON* args);
char* execute_elf_info(cJSON* args);
char* execute_elf_symbols(cJSON* args);
char* execute_elf_needed(cJSON* args);
char* execute_elf_strings(cJSON* args);
char* execute_sysinfo(cJSON* args);
char* execute_zip_list(cJSON* args);
char* execute_zip_info(cJSON* args);
char* execute_zip_extract(cJSON* args);
char* execute_zip_create(cJSON* args);
char* execute_zip_test(cJSON* args);
char* execute_dex_stats(cJSON* args);
char* execute_dex_refs(cJSON* args);
char* execute_dex_diff(cJSON* args);
char* execute_verify_apk(cJSON* args);
char* execute_proc_list(cJSON* args);
char* execute_proc_info(cJSON* args);
char* execute_proc_kill(cJSON* args);
char* execute_term_exec(cJSON* args);
char* execute_ftp_serve(cJSON* args);
char* execute_ftp_client(cJSON* args);
char* execute_apk_icon_list(cJSON* args);
char* execute_apk_icon_replace(cJSON* args);
char* execute_hash_file(cJSON* args);
char* execute_batch_rename(cJSON* args);
char* execute_chmod_path(cJSON* args);
char* execute_chown_path(cJSON* args);
char* execute_find_duplicates(cJSON* args);
char* execute_disk_usage(cJSON* args);
char* execute_split_file(cJSON* args);
char* execute_join_file(cJSON* args);
char* execute_archive_list(cJSON* args);
char* execute_archive_extract(cJSON* args);
char* execute_archive_create(cJSON* args);
char* execute_gzip_compress(cJSON* args);
char* execute_gzip_decompress(cJSON* args);
char* execute_dex_to_jar(cJSON* args);
char* execute_jar_to_dex(cJSON* args);
char* execute_decompile_java(cJSON* args);

// Helpers
int resolve_default_key_path(char *out, size_t cap);
int find_skill_file(const char* dir_path, const char* name, char* out_path, size_t out_len);
int is_path_safe(const char* path);
char* str_tolower(const char* s);
int check_safety(const char* action);
char* execute_run_command_from(const char *cmd);

// Registration extensions (tool_dispatch.c)
char* tools_execute_ext(const char* name, cJSON* args);
void tools_append_extra(cJSON* array);
const char* tools_schema_core(void);
void tools_log_tool_metrics(const char* name, const ej_metrics_delta* d);

#endif
