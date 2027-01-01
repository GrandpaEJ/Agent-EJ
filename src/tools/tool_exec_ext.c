/* Registry for the tools added on top of the original dispatcher: ELF, ZIP,
 * DEX analysis, sysinfo and APK verification.  tools_execute() consults this
 * before falling back to dynamic skills; NULL means "not handled here". */
#include "tools_internal.h"
#include <stdlib.h>
#include <string.h>

typedef struct {
    const char *name;
    char *(*fn)(cJSON *args);
} ext_entry;

static const ext_entry ext_table[] = {
    { "elf_info",    execute_elf_info    },
    { "elf_symbols", execute_elf_symbols },
    { "elf_needed",  execute_elf_needed  },
    { "elf_strings", execute_elf_strings },
    { "sysinfo",     execute_sysinfo     },
    { "zip_list",    execute_zip_list    },
    { "zip_info",    execute_zip_info    },
    { "zip_extract", execute_zip_extract },
    { "zip_create",  execute_zip_create  },
    { "zip_test",    execute_zip_test    },
    { "dex_stats",   execute_dex_stats   },
    { "dex_refs",    execute_dex_refs    },
    { "dex_diff",    execute_dex_diff    },
    { "verify_apk",  execute_verify_apk  },
    { "apk_verify",  execute_verify_apk  },
    { "proc_list",   execute_proc_list   },
    { "proc_info",   execute_proc_info   },
    { "proc_kill",   execute_proc_kill   },
    { "term_exec",   execute_term_exec   },
    { "ftp_serve",   execute_ftp_serve   },
    { "ftp_client",  execute_ftp_client  },
    { "apk_icon_list",    execute_apk_icon_list    },
    { "apk_icon_replace", execute_apk_icon_replace },
    { "hash_file",   execute_hash_file   },
    { "batch_rename", execute_batch_rename },
    { "chmod_path",  execute_chmod_path  },
    { "chown_path",  execute_chown_path  },
    { "find_duplicates", execute_find_duplicates },
    { "disk_usage",  execute_disk_usage  },
    { "split_file",  execute_split_file  },
    { "join_file",   execute_join_file   },
    { "archive_list",     execute_archive_list     },
    { "archive_extract",  execute_archive_extract  },
    { "archive_create",   execute_archive_create   },
    { "gzip_compress",    execute_gzip_compress    },
    { "gzip_decompress",  execute_gzip_decompress  },
    { "dex_to_jar",       execute_dex_to_jar       },
    { "jar_to_dex",       execute_jar_to_dex       },
    { "decompile_java",   execute_decompile_java   }
};

char *tools_execute_ext(const char *name, cJSON *args)
{
    if (!name) return NULL;
    size_t count = sizeof(ext_table) / sizeof(ext_table[0]);
    for (size_t i = 0; i < count; i++) {
        if (strcmp(name, ext_table[i].name) == 0) {
            char *out = ext_table[i].fn(args);
            /* Known tool: never fall through to dynamic skills on OOM. */
            return out ? out : strdup("{\"error\":\"out of memory\"}");
        }
    }
    return NULL;
}
