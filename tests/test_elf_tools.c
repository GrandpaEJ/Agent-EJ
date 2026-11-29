#include "cJSON.h"
#include <stdio.h>
#include <stdlib.h>

char *execute_elf_info(cJSON *args);
char *execute_elf_symbols(cJSON *args);
char *execute_elf_needed(cJSON *args);
char *execute_elf_strings(cJSON *args);

static void emit(const char *name, char *json)
{
    printf("CASE %s\n%s\n", name, json ? json : "null");
    free(json);
}

static cJSON *path_args(const char *path)
{
    cJSON *a = cJSON_CreateObject();
    cJSON_AddStringToObject(a, "path", path);
    return a;
}

static cJSON *zip_args(const char *apk, const char *entry)
{
    cJSON *a = cJSON_CreateObject();
    cJSON_AddStringToObject(a, "apk", apk);
    cJSON_AddStringToObject(a, "entry", entry);
    return a;
}

int main(int argc, char **argv)
{
    const char *zip = argc > 1 ? argv[1] : NULL;
    const char *elf = argc > 2 ? argv[2] : "/bin/ls";
    const char *bad = argc > 3 ? argv[3] : "/nonexistent-agent-ej-elf";
    cJSON *a;

    a = path_args(elf); emit("info_plain", execute_elf_info(a)); cJSON_Delete(a);
    a = path_args(elf); cJSON_AddNumberToObject(a, "limit", 10);
    emit("symbols_plain", execute_elf_symbols(a)); cJSON_Delete(a);
    a = path_args(elf);
    cJSON_AddStringToObject(a, "bind", "GLOBAL");
    cJSON_AddStringToObject(a, "type", "FUNC");
    cJSON_AddNumberToObject(a, "limit", 5);
    emit("symbols_filter", execute_elf_symbols(a)); cJSON_Delete(a);
    a = path_args(elf); cJSON_AddStringToObject(a, "name", "getenv");
    emit("symbols_name", execute_elf_symbols(a)); cJSON_Delete(a);
    a = path_args(elf); cJSON_AddStringToObject(a, "bind", "BOGUS");
    emit("symbols_bad_bind", execute_elf_symbols(a)); cJSON_Delete(a);
    a = path_args(elf); cJSON_AddStringToObject(a, "type", "BOGUS");
    emit("symbols_bad_type", execute_elf_symbols(a)); cJSON_Delete(a);
    a = path_args(elf); emit("needed_plain", execute_elf_needed(a)); cJSON_Delete(a);
    a = path_args(elf); cJSON_AddNumberToObject(a, "min", 8);
    cJSON_AddNumberToObject(a, "limit", 100);
    emit("strings_plain", execute_elf_strings(a)); cJSON_Delete(a);
    a = path_args(elf); cJSON_AddStringToObject(a, "filter", "libc");
    cJSON_AddNumberToObject(a, "min", 4);
    emit("strings_filter", execute_elf_strings(a)); cJSON_Delete(a);
    a = path_args(elf); cJSON_AddNumberToObject(a, "offset", 0x1000);
    cJSON_AddNumberToObject(a, "min", 16);
    cJSON_AddNumberToObject(a, "limit", 20);
    emit("strings_offset", execute_elf_strings(a)); cJSON_Delete(a);
    a = path_args(bad); emit("info_missing", execute_elf_info(a)); cJSON_Delete(a);

    if (zip) {
        a = zip_args(zip, "bin/ls"); emit("info_apk", execute_elf_info(a)); cJSON_Delete(a);
        a = zip_args(zip, "bin/ls"); cJSON_AddNumberToObject(a, "limit", 20);
        emit("symbols_apk", execute_elf_symbols(a)); cJSON_Delete(a);
        a = zip_args(zip, "bin/ls"); cJSON_AddNumberToObject(a, "min", 8);
        cJSON_AddNumberToObject(a, "limit", 50);
        emit("strings_apk", execute_elf_strings(a)); cJSON_Delete(a);
        a = zip_args(zip, "bin/ls-stored");
        emit("info_apk_stored", execute_elf_info(a)); cJSON_Delete(a);
        a = zip_args(zip, "bin/ls-stored"); cJSON_AddNumberToObject(a, "limit", 20);
        emit("strings_apk_stored", execute_elf_strings(a)); cJSON_Delete(a);
        a = zip_args(zip, "bad.txt"); emit("info_apk_invalid", execute_elf_info(a)); cJSON_Delete(a);
        a = zip_args(zip, "bad.txt"); emit("strings_apk_invalid", execute_elf_strings(a)); cJSON_Delete(a);
        a = zip_args(zip, "no/such/entry");
        emit("info_apk_missing", execute_elf_info(a)); cJSON_Delete(a);
    }
    return 0;
}
