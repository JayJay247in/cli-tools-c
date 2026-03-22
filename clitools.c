/*
 * ============================================================
 *  CLI TOOLS — mydu + myfind combined utility
 *  C Projects Series — Project #17
 *
 *  Two tools in one binary:
 *
 *  MYDU  — disk usage analyser
 *    ./clitools du [path] [-h] [-d N] [-s] [-t type]
 *                         [-j] [--top N] [--color]
 *
 *  MYFIND — file finder / searcher
 *    ./clitools find [path] [-n pattern] [-s +/-size]
 *                           [-t f|d|l] [-newer file]
 *                           [-empty] [-exec cmd] [-j]
 *                           [--color]
 *
 *  Features:
 *    Recursive directory traversal (opendir/readdir/stat)
 *    Human-readable size formatting (B/KB/MB/GB/TB)
 *    Depth-limited traversal (-d N)
 *    File type filtering (-t f/d/l)
 *    fnmatch pattern matching (-n "*.c")
 *    Size filter (-s +1M / -s -500K / -s 4K)
 *    Modification time filter (-newer file)
 *    Empty file/dir filter (-empty)
 *    -exec command substitution ({} placeholder)
 *    Sort by size (--sort) or name (--sort-name)
 *    Top-N largest entries (--top N)
 *    ANSI color output (--color)
 *    JSON output mode (-j)
 *    Symlink handling (follow or skip)
 *    .gitignore-style ignore file (.duignore)
 *    Permission error handling (continue on EACCES)
 *
 *  Compile: gcc clitools.c -o clitools -Wall
 *  Test:    ./clitools du .
 *           ./clitools find . -n "*.c"
 * ============================================================
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dirent.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#include <errno.h>
#include <time.h>
#include <ctype.h>
#include <fnmatch.h>
#include <limits.h>

/* ──────────────────────────────────────────
   CONSTANTS
────────────────────────────────────────── */
#define MAX_PATH       2048
#define MAX_ENTRIES    65536
#define MAX_IGNORE     256
#define MAX_IGNORE_LEN 256

/* ──────────────────────────────────────────
   COLOUR CODES
────────────────────────────────────────── */
#define C_RESET  "\033[0m"
#define C_BOLD   "\033[1m"
#define C_BLUE   "\033[34;1m"
#define C_CYAN   "\033[36m"
#define C_GREEN  "\033[32m"
#define C_YELLOW "\033[33m"
#define C_RED    "\033[31m"
#define C_GRAY   "\033[90m"
#define C_LINK   "\033[36;4m"

/* ──────────────────────────────────────────
   FILE ENTRY (for sorting / top-N)
────────────────────────────────────────── */
typedef struct {
    char   path[MAX_PATH];
    long   size;
    int    is_dir;
    time_t mtime;
} Entry;

/* ──────────────────────────────────────────
   GLOBAL OPTIONS
────────────────────────────────────────── */
static int    opt_human      = 0;
static int    opt_max_depth  = -1;
static int    opt_sort_size  = 0;
static int    opt_sort_name  = 0;
static int    opt_color      = 0;
static int    opt_json       = 0;
static int    opt_top_n      = 0;
static int    opt_summary    = 0;  /* -s: show only total */
static char   opt_ftype      = 0;  /* 'f' 'd' 'l' 0=any */
static char   opt_pattern[MAX_PATH] = {0};
static long   opt_size_min   = LONG_MIN;
static long   opt_size_max   = LONG_MAX;
static char   opt_newer[MAX_PATH] = {0};
static int    opt_empty      = 0;
static char   opt_exec[MAX_PATH] = {0};
static int    opt_follow_sym = 0;

/* Ignore patterns (.duignore) */
static char   ignore_patterns[MAX_IGNORE][MAX_IGNORE_LEN];
static int    ignore_count = 0;

/* Results store */
static Entry  results[MAX_ENTRIES];
static int    result_count = 0;

/* Statistics */
static long   total_files = 0;
static long   total_dirs  = 0;
static long   total_bytes = 0;

/* ──────────────────────────────────────────
   HUMAN-READABLE SIZE
────────────────────────────────────────── */
void fmt_size(long bytes, char *out, int out_sz) {
    if (bytes < 0) { snprintf(out, out_sz, "0"); return; }
    const char *units[] = {"B","KB","MB","GB","TB"};
    double val = (double)bytes;
    int u = 0;
    while (val >= 1024.0 && u < 4) { val /= 1024.0; u++; }
    if (u == 0) snprintf(out, out_sz, "%ldB", bytes);
    else        snprintf(out, out_sz, "%.1f%s", val, units[u]);
}

/* Parse size string like "+1M" "-500K" "4K" "2G" */
long parse_size(const char *s) {
    char *end;
    long val = strtol(s, &end, 10);
    if      (*end=='K'||*end=='k') val *= 1024;
    else if (*end=='M'||*end=='m') val *= 1024*1024;
    else if (*end=='G'||*end=='g') val *= 1024*1024*1024;
    return val;
}

/* ──────────────────────────────────────────
   BAR CHART — ASCII usage bar
────────────────────────────────────────── */
void print_bar(long size, long max_size, int width) {
    if (max_size <= 0 || width <= 0) return;
    int filled = (int)((double)size / max_size * width);
    if (filled > width) filled = width;
    printf("[");
    for (int i = 0; i < filled; i++)     printf(opt_color?"\033[32m#"C_RESET:"#");
    for (int i = filled; i < width; i++) printf(opt_color?C_GRAY"."C_RESET:".");
    printf("]");
}

/* ──────────────────────────────────────────
   COLOUR HELPERS
────────────────────────────────────────── */
const char *color_for_entry(int is_dir, int is_link) {
    if (!opt_color) return "";
    if (is_link)    return C_LINK;
    if (is_dir)     return C_BLUE;
    return C_RESET;
}

/* ──────────────────────────────────────────
   IGNORE PATTERNS — load .duignore
────────────────────────────────────────── */
void load_ignore(const char *dir) {
    char path[MAX_PATH];
    snprintf(path, MAX_PATH, "%s/.duignore", dir);
    FILE *fp = fopen(path, "r");
    if (!fp) {
        /* Also try .gitignore for convenience */
        snprintf(path, MAX_PATH, "%s/.gitignore", dir);
        fp = fopen(path, "r");
        if (!fp) return;
    }
    char line[MAX_IGNORE_LEN];
    while (fgets(line, sizeof(line), fp) && ignore_count < MAX_IGNORE) {
        int l = (int)strlen(line);
        while (l > 0 && (line[l-1]=='\n'||line[l-1]=='\r'||line[l-1]==' '))
            line[--l] = '\0';
        if (!line[0] || line[0]=='#') continue;
        strncpy(ignore_patterns[ignore_count++], line, MAX_IGNORE_LEN-1);
    }
    fclose(fp);
}

int is_ignored(const char *name) {
    for (int i = 0; i < ignore_count; i++)
        if (fnmatch(ignore_patterns[i], name, FNM_PATHNAME) == 0)
            return 1;
    return 0;
}

/* ──────────────────────────────────────────
   SORT COMPARATORS
────────────────────────────────────────── */
int cmp_by_size_desc(const void *a, const void *b) {
    long diff = ((Entry*)b)->size - ((Entry*)a)->size;
    return (diff > 0) - (diff < 0);
}
int cmp_by_name_asc(const void *a, const void *b) {
    return strcmp(((Entry*)a)->path, ((Entry*)b)->path);
}

/* ──────────────────────────────────────────
   EXEC — run command with {} substitution
────────────────────────────────────────── */
void run_exec(const char *path) {
    char cmd[MAX_PATH * 2];
    const char *pos = strstr(opt_exec, "{}");
    if (pos) {
        int pre = (int)(pos - opt_exec);
        snprintf(cmd, sizeof(cmd), "%.*s%s%s", pre, opt_exec, path, pos + 2);
    } else {
        snprintf(cmd, sizeof(cmd), "%s %s", opt_exec, path);
    }
    system(cmd);
}

/* ============================================================
   MYDU — recursive disk usage
   Returns total bytes under path.
   Prints each directory as it's calculated.
   ============================================================ */
long du_walk(const char *path, int depth) {
    struct stat st;
    int stat_ret;

    /* Use lstat to detect symlinks */
    stat_ret = lstat(path, &st);
    if (stat_ret != 0) {
        if (errno != EACCES && errno != ENOENT)
            fprintf(stderr, "  stat '%s': %s\n", path, strerror(errno));
        return 0;
    }

    /* Symlink: optionally follow */
    if (S_ISLNK(st.st_mode)) {
        if (!opt_follow_sym) return 0;
        if (stat(path, &st) != 0) return 0;
    }

    /* Regular file */
    if (S_ISREG(st.st_mode)) {
        total_files++;
        total_bytes += st.st_size;
        return st.st_size;
    }

    /* Directory */
    if (!S_ISDIR(st.st_mode)) return 0;

    /* Depth limit */
    if (opt_max_depth >= 0 && depth > opt_max_depth) return 0;

    DIR *d = opendir(path);
    if (!d) {
        if (errno != EACCES)
            fprintf(stderr, "  opendir '%s': %s\n", path, strerror(errno));
        return 0;
    }

    total_dirs++;
    long total = 0;
    struct dirent *e;

    while ((e = readdir(d)) != NULL) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        if (is_ignored(e->d_name)) continue;

        char child[MAX_PATH];
        snprintf(child, MAX_PATH, "%s/%s", path, e->d_name);
        total += du_walk(child, depth + 1);
    }
    closedir(d);

    /* Store result for this directory */
    if (result_count < MAX_ENTRIES) {
        strncpy(results[result_count].path, path, MAX_PATH-1);
        results[result_count].size   = total;
        results[result_count].is_dir = 1;
        results[result_count].mtime  = st.st_mtime;
        result_count++;
    }

    return total;
}

void du_print(long max_size) {
    /* Sort if requested */
    if (opt_sort_size) qsort(results, result_count, sizeof(Entry), cmp_by_size_desc);
    if (opt_sort_name) qsort(results, result_count, sizeof(Entry), cmp_by_name_asc);

    int show = result_count;
    if (opt_top_n > 0 && opt_top_n < show) show = opt_top_n;

    if (opt_json) {
        printf("[\n");
        for (int i = 0; i < show; i++) {
            char sz[32]; fmt_size(results[i].size, sz, sizeof(sz));
            printf("  {\"path\":\"%s\",\"size\":%ld,\"size_h\":\"%s\"}%s\n",
                   results[i].path, results[i].size, sz,
                   i < show-1 ? "," : "");
        }
        printf("]\n");
        return;
    }

    for (int i = 0; i < show; i++) {
        char sz[32];
        if (opt_human) fmt_size(results[i].size, sz, sizeof(sz));
        else           snprintf(sz, sizeof(sz), "%ld", results[i].size);

        if (opt_color) printf(C_BLUE);
        printf("%-10s  ", sz);
        if (opt_color) printf(C_RESET);

        if (max_size > 0)
            print_bar(results[i].size, max_size, 20);

        const char *col = color_for_entry(results[i].is_dir, 0);
        printf("  %s%s%s\n", col, results[i].path, opt_color?C_RESET:"");
    }
}

/* ============================================================
   MYFIND — recursive file finder
   Matches files against filters and prints/execs.
   ============================================================ */
void find_walk(const char *path, int depth, time_t newer_than) {
    struct stat st;

    if (lstat(path, &st) != 0) return;

    int is_link = S_ISLNK(st.st_mode);
    int is_reg  = S_ISREG(st.st_mode);
    (void)(S_ISDIR(st.st_mode) || (is_link && opt_follow_sym));

    /* Type filter */
    if (opt_ftype) {
        if (opt_ftype == 'f' && !is_reg)  goto descend;
        if (opt_ftype == 'd' && !S_ISDIR(st.st_mode)) goto descend;
        if (opt_ftype == 'l' && !is_link)  goto descend;
    }

    {
        /* Get the basename for pattern matching */
        const char *base = strrchr(path, '/');
        base = base ? base + 1 : path;

        /* Pattern match */
        if (opt_pattern[0] && fnmatch(opt_pattern, base, 0) != 0)
            goto descend;

        /* Size filter */
        if (st.st_size < opt_size_min || st.st_size > opt_size_max)
            goto descend;

        /* -newer: modification time filter */
        if (newer_than > 0 && st.st_mtime <= newer_than)
            goto descend;

        /* -empty: files with size 0 or empty directories */
        if (opt_empty) {
            if (is_reg && st.st_size != 0) goto descend;
            if (S_ISDIR(st.st_mode)) {
                DIR *dd = opendir(path); int cnt = 0;
                if (dd) {
                    struct dirent *ee;
                    while ((ee=readdir(dd))!=NULL)
                        if (strcmp(ee->d_name,".")&&strcmp(ee->d_name,"..")) cnt++;
                    closedir(dd);
                }
                if (cnt != 0) goto descend;
            }
        }

        /* ── MATCH ── */
        if (opt_json) {
            char sz[32]; fmt_size(st.st_size, sz, sizeof(sz));
            char ts[32]; struct tm *t = localtime(&st.st_mtime);
            strftime(ts, sizeof(ts), "%Y-%m-%d %H:%M", t);
            if (result_count < MAX_ENTRIES) {
                strncpy(results[result_count].path, path, MAX_PATH-1);
                results[result_count].size  = st.st_size;
                results[result_count].is_dir = S_ISDIR(st.st_mode);
                results[result_count].mtime  = st.st_mtime;
                result_count++;
            }
        } else {
            const char *col = color_for_entry(S_ISDIR(st.st_mode), is_link);
            if (opt_human) {
                char sz[32]; fmt_size(st.st_size, sz, sizeof(sz));
                char ts[32]; struct tm *tm_i = localtime(&st.st_mtime);
                strftime(ts, sizeof(ts), "%Y-%m-%d %H:%M", tm_i);
                printf("%-10s  %-16s  %s%s%s\n",
                       sz, ts, col, path, opt_color?C_RESET:"");
            } else {
                printf("%s%s%s\n", col, path, opt_color?C_RESET:"");
            }
        }

        /* -exec */
        if (opt_exec[0]) run_exec(path);

        total_files += is_reg;
        total_dirs  += S_ISDIR(st.st_mode);
        total_bytes += st.st_size;
    }

descend:
    /* Recurse into directories */
    if (!S_ISDIR(st.st_mode)) return;
    if (opt_max_depth >= 0 && depth >= opt_max_depth) return;

    DIR *d = opendir(path);
    if (!d) return;

    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        if (!strcmp(e->d_name,".")||!strcmp(e->d_name,"..")) continue;
        if (is_ignored(e->d_name)) continue;
        char child[MAX_PATH];
        snprintf(child, MAX_PATH, "%s/%s", path, e->d_name);
        find_walk(child, depth + 1, newer_than);
    }
    closedir(d);
}

/* ──────────────────────────────────────────
   HELP TEXT
────────────────────────────────────────── */
void usage_du(const char *prog) {
    printf("\n%s du%s — disk usage analyser\n\n",
           opt_color?C_BOLD:"", opt_color?C_RESET:"");
    printf("Usage: %s du [path] [options]\n\n", prog);
    printf("  path           Directory to analyse (default: .)\n\n");
    printf("Options:\n");
    printf("  -h             Human-readable sizes (KB/MB/GB)\n");
    printf("  -d N           Max recursion depth\n");
    printf("  -s             Summary only (grand total)\n");
    printf("  -t f|d         Count only files (f) or dirs (d)\n");
    printf("  --top N        Show only top N largest entries\n");
    printf("  --sort         Sort by size descending\n");
    printf("  --sort-name    Sort by name\n");
    printf("  --color        Enable ANSI colour output\n");
    printf("  -j             JSON output\n");
    printf("  -L             Follow symlinks\n\n");
    printf("Examples:\n");
    printf("  %s du .\n", prog);
    printf("  %s du /var/log -h --sort --top 10\n", prog);
    printf("  %s du . -h -d 2 --color\n\n", prog);
}

void usage_find(const char *prog) {
    printf("\n%s find%s — file finder\n\n",
           opt_color?C_BOLD:"", opt_color?C_RESET:"");
    printf("Usage: %s find [path] [options]\n\n", prog);
    printf("  path             Root directory (default: .)\n\n");
    printf("Options:\n");
    printf("  -n pattern       Name pattern (supports * and ?), e.g. \"*.c\"\n");
    printf("  -t f|d|l         Type: f=file, d=dir, l=symlink\n");
    printf("  -s [+/-]size     Size filter: +1M (>1MB), -500K (<500KB), 4K (exact)\n");
    printf("  -newer file      Files modified after 'file'\n");
    printf("  -empty           Empty files or empty directories\n");
    printf("  -exec cmd        Run cmd for each match ({} = path)\n");
    printf("  -d N             Max recursion depth\n");
    printf("  -h               Show sizes and timestamps\n");
    printf("  --sort           Sort results by size\n");
    printf("  --sort-name      Sort results by name\n");
    printf("  --color          Enable ANSI colour output\n");
    printf("  -j               JSON output\n");
    printf("  -L               Follow symlinks\n\n");
    printf("Examples:\n");
    printf("  %s find . -n \"*.c\"\n", prog);
    printf("  %s find . -t f -s +1M -h\n", prog);
    printf("  %s find . -n \"*.log\" -s +10M -exec rm {}\n", prog);
    printf("  %s find . -empty\n", prog);
    printf("  %s find . -newer Makefile -n \"*.c\"\n\n", prog);
}

/* ──────────────────────────────────────────
   ARGUMENT PARSING — shared between modes
────────────────────────────────────────── */
char *parse_args(int argc, char *argv[], int start) {
    static char path[MAX_PATH] = ".";

    for (int i = start; i < argc; i++) {
        if (!strcmp(argv[i], "-h"))           opt_human     = 1;
        else if (!strcmp(argv[i], "-s"))      opt_summary   = 1;
        else if (!strcmp(argv[i], "-L"))      opt_follow_sym= 1;
        else if (!strcmp(argv[i], "--color")) opt_color     = 1;
        else if (!strcmp(argv[i], "--colour"))opt_color     = 1;
        else if (!strcmp(argv[i], "-j"))      opt_json      = 1;
        else if (!strcmp(argv[i], "--sort"))  opt_sort_size = 1;
        else if (!strcmp(argv[i], "--sort-name")) opt_sort_name = 1;
        else if (!strcmp(argv[i], "-empty"))  opt_empty     = 1;

        else if (!strcmp(argv[i], "-d") && i+1 < argc)
            opt_max_depth = atoi(argv[++i]);

        else if (!strcmp(argv[i], "--top") && i+1 < argc)
            opt_top_n = atoi(argv[++i]);

        else if (!strcmp(argv[i], "-n") && i+1 < argc)
            strncpy(opt_pattern, argv[++i], MAX_PATH-1);

        else if (!strcmp(argv[i], "-t") && i+1 < argc)
            opt_ftype = argv[++i][0];

        else if (!strcmp(argv[i], "-s") && i+1 < argc) {
            const char *sv = argv[++i];
            if (sv[0] == '+') { opt_size_min = parse_size(sv+1); opt_size_max = LONG_MAX; }
            else if (sv[0] == '-') { opt_size_min = 0; opt_size_max = parse_size(sv+1); }
            else { long v = parse_size(sv); opt_size_min = v; opt_size_max = v; }
        }

        else if (!strcmp(argv[i], "-newer") && i+1 < argc) {
            strncpy(opt_newer, argv[++i], MAX_PATH-1);
        }

        else if (!strcmp(argv[i], "-exec") && i+1 < argc)
            strncpy(opt_exec, argv[++i], MAX_PATH-1);

        else if (argv[i][0] != '-')
            strncpy(path, argv[i], MAX_PATH-1);
    }
    return path;
}

/* ──────────────────────────────────────────
   PRINT SUMMARY
────────────────────────────────────────── */
void print_summary() {
    if (opt_json) return;
    char sz[32]; fmt_size(total_bytes, sz, sizeof(sz));
    printf("\n%s", opt_color?C_GRAY:"");
    printf("  Files: %ld   Dirs: %ld   Total: %s",
           total_files, total_dirs, sz);
    printf("%s\n\n", opt_color?C_RESET:"");
}

/* ──────────────────────────────────────────
   MAIN
────────────────────────────────────────── */
int main(int argc, char *argv[]) {
    const char *prog = argv[0];

    if (argc < 2 || !strcmp(argv[1], "--help") || !strcmp(argv[1], "-?")) {
        printf("\n%s du%s    — disk usage\n", opt_color?C_BOLD:"",opt_color?C_RESET:"");
        printf("%s find%s  — file finder\n\n", opt_color?C_BOLD:"",opt_color?C_RESET:"");
        printf("  %s du [path] [options]\n", prog);
        printf("  %s find [path] [options]\n\n", prog);
        printf("  %s du --help\n", prog);
        printf("  %s find --help\n\n", prog);
        return 0;
    }

    /* ── DU MODE ── */
    if (!strcmp(argv[1], "du")) {
        if (argc >= 3 && (!strcmp(argv[2],"--help")||!strcmp(argv[2],"-?"))) {
            usage_du(prog); return 0;
        }

        char *path = parse_args(argc, argv, 2);
        load_ignore(path);

        /* Header */
        if (!opt_json) {
            printf("\n%sDisk Usage: %s%s\n",
                   opt_color?C_BOLD:"", path, opt_color?C_RESET:"");
            if (opt_max_depth >= 0)
                printf("  Depth limit: %d\n", opt_max_depth);
            printf("\n");
        }

        long grand_total = du_walk(path, 0);

        /* Always add the root itself */
        if (result_count < MAX_ENTRIES) {
            strncpy(results[result_count].path, path, MAX_PATH-1);
            results[result_count].size   = grand_total;
            results[result_count].is_dir = 1;
            result_count++;
        }

        if (opt_summary) {
            char sz[32];
            if (opt_human) fmt_size(grand_total, sz, sizeof(sz));
            else           snprintf(sz, sizeof(sz), "%ld", grand_total);
            printf("%s\t%s\n", sz, path);
        } else {
            /* Find max for bar chart */
            long max_sz = 0;
            for (int i = 0; i < result_count; i++)
                if (results[i].size > max_sz) max_sz = results[i].size;
            du_print(max_sz);
        }

        print_summary();
        return 0;
    }

    /* ── FIND MODE ── */
    if (!strcmp(argv[1], "find")) {
        if (argc >= 3 && (!strcmp(argv[2],"--help")||!strcmp(argv[2],"-?"))) {
            usage_find(prog); return 0;
        }

        char *path = parse_args(argc, argv, 2);
        load_ignore(path);

        /* Resolve -newer mtime */
        time_t newer_than = 0;
        if (opt_newer[0]) {
            struct stat nst;
            if (stat(opt_newer, &nst) == 0) newer_than = nst.st_mtime;
            else fprintf(stderr, "  Warning: -newer '%s' not found\n", opt_newer);
        }

        if (!opt_json) {
            printf("\n%sFind: %s%s", opt_color?C_BOLD:"", path, opt_color?C_RESET:"");
            if (opt_pattern[0]) printf("  pattern: %s%s%s",
                opt_color?C_YELLOW:"", opt_pattern, opt_color?C_RESET:"");
            if (opt_ftype)      printf("  type: %c", opt_ftype);
            if (opt_empty)      printf("  [empty]");
            printf("\n\n");
        }

        if (opt_human && !opt_json)
            printf("  %-10s  %-16s  %sPath%s\n",
                   "Size", "Modified",
                   opt_color?C_BOLD:"", opt_color?C_RESET:"");

        find_walk(path, 0, newer_than);

        /* JSON output for find */
        if (opt_json) {
            if (opt_sort_size) qsort(results,result_count,sizeof(Entry),cmp_by_size_desc);
            if (opt_sort_name) qsort(results,result_count,sizeof(Entry),cmp_by_name_asc);
            printf("[\n");
            for (int i = 0; i < result_count; i++) {
                char sz[32]; fmt_size(results[i].size, sz, sizeof(sz));
                char ts[32]; struct tm *t = localtime(&results[i].mtime);
                strftime(ts, sizeof(ts), "%Y-%m-%d %H:%M", t);
                printf("  {\"path\":\"%s\",\"size\":%ld,\"size_h\":\"%s\",\"mtime\":\"%s\"}%s\n",
                       results[i].path, results[i].size, sz, ts,
                       i<result_count-1?",":"");
            }
            printf("]\n");
        }

        /* Sort + print summary for find */
        if (!opt_json && (opt_sort_size || opt_sort_name)) {
            printf("\n  Sorted results:\n");
            if (opt_sort_size) qsort(results,result_count,sizeof(Entry),cmp_by_size_desc);
            if (opt_sort_name) qsort(results,result_count,sizeof(Entry),cmp_by_name_asc);
            int show = (opt_top_n > 0 && opt_top_n < result_count) ? opt_top_n : result_count;
            for (int i = 0; i < show; i++) {
                char sz[32]; fmt_size(results[i].size, sz, sizeof(sz));
                const char *col = color_for_entry(results[i].is_dir, 0);
                printf("  %-10s  %s%s%s\n", sz, col,
                       results[i].path, opt_color?C_RESET:"");
            }
        }

        print_summary();
        return 0;
    }

    /* Unknown subcommand */
    fprintf(stderr, "Unknown command '%s'. Use 'du' or 'find'.\n", argv[1]);
    fprintf(stderr, "Run '%s --help' for usage.\n", prog);
    return 1;
}