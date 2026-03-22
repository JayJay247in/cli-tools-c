# CLI Tools in C — mydu + myfind

> **C Projects Series — Project #17**  
> Two Unix utility tools in one binary: `du` (disk usage analyser) and `find` (file finder). Built with recursive `opendir`/`readdir`/`stat` traversal, `fnmatch` pattern matching, human-readable sizes, ASCII bar charts, ANSI color output, JSON output, sorting, depth limits, `-exec` command substitution, and `.gitignore`-style ignore files.

---

## What This Project Covers

| Concept | Where It's Used |
|---|---|
| `opendir()` / `readdir()` | Recursive directory traversal |
| `stat()` / `lstat()` | File size, type, permissions, mtime |
| `S_ISREG`, `S_ISDIR`, `S_ISLNK` | File type classification macros |
| `fnmatch()` | Wildcard pattern matching (`*.c`, `log_*`) |
| Recursion with depth limit | `-d N` stops at N levels deep |
| `qsort` with comparators | Sort by size descending or name ascending |
| `st_mtime` filter | `-newer file` — modification time comparison |
| Human-readable size | B/KB/MB/GB/TB with 1024 divisions |
| ASCII bar chart | Proportional `#` bars scaled to max entry |
| ANSI color output | `--color` — blue dirs, cyan links |
| JSON output | `-j` — machine-readable results |
| `argc`/`argv` flag parsing | Full flag loop with `strcmp` dispatch |
| `-exec` substitution | `{}` replaced with matched file path |
| `.gitignore`-style ignore | `.duignore` loaded via `fnmatch` |
| `errno` graceful handling | `EACCES` skipped, others reported |

---

## How to Compile

```bash
gcc clitools.c -o clitools -Wall
```

---

## Usage — `du` (Disk Usage)

```bash
./clitools du [path] [options]
```

| Flag | Description |
|---|---|
| `-h` | Human-readable sizes (KB/MB/GB) |
| `-d N` | Limit recursion to N levels |
| `-s` | Summary only (grand total) |
| `--sort` | Sort by size descending |
| `--sort-name` | Sort alphabetically |
| `--top N` | Show only top N largest |
| `--color` | ANSI colour output |
| `-j` | JSON output |
| `-L` | Follow symlinks |

```bash
./clitools du .                          # analyse current dir
./clitools du /var/log -h                # human-readable sizes
./clitools du . -h --sort --top 10       # top 10 largest dirs
./clitools du . -h -d 2 --color          # depth 2, with colour
./clitools du . -j --sort                # JSON output
```

---

## Usage — `find` (File Finder)

```bash
./clitools find [path] [options]
```

| Flag | Description |
|---|---|
| `-n pattern` | Name pattern: `*.c`, `log_*`, `README*` |
| `-t f\|d\|l` | Type: `f`=file, `d`=directory, `l`=symlink |
| `-s [+/-]size` | `+1M` (>1MB), `-500K` (<500KB), `4K` (exact) |
| `-newer file` | Files modified more recently than `file` |
| `-empty` | Empty files or empty directories |
| `-exec cmd` | Run `cmd` for each match (`{}` = path) |
| `-d N` | Limit recursion depth |
| `-h` | Show sizes and timestamps |
| `--sort` | Sort by size |
| `--color` | ANSI colour output |
| `-j` | JSON output |

```bash
./clitools find . -n "*.c"                         # find all C files
./clitools find . -n "*.c" -h                      # with sizes + dates
./clitools find . -t f -s +1M                      # files over 1MB
./clitools find . -n "*.log" -s +10M -exec rm {}   # delete large logs
./clitools find . -newer Makefile -n "*.c"         # changed since Makefile
./clitools find . -empty                           # empty files/dirs
./clitools find . -n "*.json" -j                   # JSON output
```

---

## Output Examples

### `du` with bars
```
Disk Usage: .

2.6GB       [####################]  .
2.0GB       [###############.....]  ./.cache
1.4GB       [##########..........]  ./.cache/uv
612.6MB     [####................]  ./.npm-global

  Files: 60792   Dirs: 6063   Total: 2.6GB
```

### `find -h`
```
  Size        Modified          Path
25.7KB      2026-03-22 13:24  ./clitools.c
40.6KB      2026-03-18 17:11  ./compiler.c
19.6KB      2026-03-22 11:33  ./webserver.c
```

---

## `.duignore` — Ignore File

Create `.duignore` in the target directory (or `.gitignore` is read automatically):

```
node_modules
.cache
*.log
build/
dist/
```

---

## Key Concepts Explained

### `stat()` vs `lstat()` — The Symlink Difference
```c
lstat(path, &st);  // does NOT follow symlinks — st_mode reflects the link itself
stat(path, &st);   // DOES follow symlinks — st_mode reflects the target

if (S_ISLNK(st.st_mode)) { ... }  // only ever true with lstat
if (S_ISREG(st.st_mode)) { ... }  // regular file
if (S_ISDIR(st.st_mode)) { ... }  // directory
```
Always use `lstat` first to detect symlinks. Using `stat` on a symlink pointing to its parent directory causes infinite recursion.

### Recursive Traversal
```c
DIR *d = opendir(path);
struct dirent *e;
while ((e = readdir(d)) != NULL) {
    if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
    char child[MAX_PATH];
    snprintf(child, MAX_PATH, "%s/%s", path, e->d_name);
    walk(child, depth + 1);   // recurse
}
closedir(d);
```
Skip `.` and `..` to avoid infinite loops. Build the full child path before recursing.

### `fnmatch()` — Wildcard Matching
```c
fnmatch("*.c",    "main.c",   0) == 0   // MATCH
fnmatch("log_*",  "log_2026", 0) == 0   // MATCH
fnmatch("*.txt",  "main.c",   0) != 0   // NO MATCH
```
`fnmatch` matches a filename against a glob pattern. `*` = any characters, `?` = one character, `[abc]` = character class. This is how `bash` expands `*.c` in the shell.

### Human-Readable Size
```c
double val = (double)bytes;
int u = 0;
while (val >= 1024.0 && u < 4) { val /= 1024.0; u++; }
// u=0:B, u=1:KB, u=2:MB, u=3:GB, u=4:TB
```
Divide by 1024 until below 1024. The counter tracks which unit to display. Same algorithm as `ls -h` and `df -h`.

### ASCII Bar Chart
```c
int filled = (int)((double)size / max_size * width);
for (int i = 0; i < width; i++)
    printf(i < filled ? "#" : ".");
```
Proportional to the largest entry. Same technique as `htop` CPU bars.

### `-exec` Command Substitution
```c
// -exec rm {}  →  rm ./path/to/file
const char *pos = strstr(opt_exec, "{}");
snprintf(cmd, sizeof(cmd), "%.*s%s%s",
         (int)(pos - opt_exec), opt_exec,  // before {}
         path,                              // substitute path
         pos + 2);                          // after {}
system(cmd);
```
Find the `{}` placeholder, split the command around it, insert the actual path. This is how `find -exec` works in GNU findutils.

### `errno` Graceful Handling
```c
DIR *d = opendir(path);
if (!d) {
    if (errno != EACCES)  // permission denied — skip silently
        perror(path);     // other errors — report
    return 0;             // continue traversal
}
```
`EACCES` (permission denied) is common in system directories. Printing an error for every locked directory would flood output. Other errors (disk errors, etc.) are still reported.

---

## Concepts Practiced (Roadmap Reference)

1. ✅ `opendir`/`readdir`/`closedir` — directory streams
2. ✅ `stat`/`lstat` — file metadata and type detection
3. ✅ `S_ISREG`, `S_ISDIR`, `S_ISLNK` type macros
4. ✅ `fnmatch()` — wildcard glob matching
5. ✅ Recursion with configurable depth limit
6. ✅ `qsort` with size and name comparators
7. ✅ `st_mtime` modification time filter
8. ✅ Human-readable size (B/KB/MB/GB/TB)
9. ✅ ASCII bar chart scaled to max entry
10. ✅ ANSI color output with flag guard
11. ✅ JSON output mode
12. ✅ `argc`/`argv` flag parsing loop
13. ✅ `-exec` substitution with `system()`
14. ✅ `.gitignore`-style ignore patterns
15. ✅ `errno` graceful error handling
16. ✅ `LONG_MIN`/`LONG_MAX` for size range bounds

---

## What's New Compared to Project #16

| Feature | Project #16 (Web Server) | Project #17 (CLI Tools) |
|---|---|---|
| Domain | Network I/O | Filesystem analysis |
| Core API | Sockets/HTTP | `stat`/`opendir`/`fnmatch` |
| Pattern matching | URL routing | `fnmatch()` glob |
| Output format | HTTP responses | Terminal tables + JSON |
| New concept | HTTP parsing, `pthread_cond_t` | `stat` metadata, `fnmatch` |

---

## How to Push to GitHub

```bash
mkdir ~/projects/cli-tools-c
cd ~/projects/cli-tools-c
cp ~/Downloads/clitools.c .
cp ~/Downloads/README.md .
echo "clitools" > .gitignore

git init
git add clitools.c README.md .gitignore
git commit -m "Initial commit: CLI Tools (mydu + myfind) in C"
git remote add origin https://github.com/yourusername/cli-tools-c.git
git branch -M main
git push -u origin main
```

---

## Author

Built as part of a hands-on C programming learning series.  
Focus: system-level thinking, memory awareness, and real-world problem solving.