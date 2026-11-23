/*
 * os_shell - Shell Simulator with File System Persistence
 * CPS 356 Operating Systems - Project 3
 *
 * The entire file system lives inside ONE binary file on the host
 * (the "virtual disk", default name: vdisk.bin).
 *
 * Virtual disk layout (written/read as one contiguous structure):
 *
 *   +------------+--------------------+--------------+------------------+
 *   | Superblock | Entry table        | Block bitmap | Data blocks      |
 *   | (geometry) | (MAX_ENTRIES slots)| (1 byte/blk) | NUM_BLOCKS * 512 |
 *   +------------+--------------------+--------------+------------------+
 *
 *  - Every file and directory is one Entry (similar to an inode).
 *  - Directories store no data blocks: a directory's contents are all
 *    in-use entries whose `parent` field equals the directory's index.
 *  - File contents are stored in fixed-size data blocks; each file
 *    keeps a direct list of the blocks it owns.
 *  - Entry 0 is always the root directory "/".
 *
 * The disk is loaded into memory at startup, saved after every command
 * that changes it, and saved again on `exit` (or end of input).
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

/* ---------- Virtual disk geometry ---------- */
#define DISK_MAGIC       0x5346534Fu   /* "OSFS" */
#define DISK_VERSION     1u
#define MAX_ENTRIES      128           /* max files + directories      */
#define BLOCK_SIZE       512           /* bytes per data block         */
#define NUM_BLOCKS       256           /* 256 * 512 = 128 KB of data   */
#define MAX_NAME         64            /* incl. terminating '\0'       */
#define MAX_FILE_BLOCKS  16            /* direct blocks per file       */
#define MAX_FILE_SIZE    (MAX_FILE_BLOCKS * BLOCK_SIZE)   /* 8 KB      */

#define ROOT             0
#define NO_BLOCK         (-1)

/* ---------- Shell limits ---------- */
#define MAX_LINE         (MAX_FILE_SIZE + 1024)
#define MAX_TOKENS       32
#define MAX_PATH         2048

typedef enum { TYPE_FREE = 0, TYPE_FILE = 1, TYPE_DIR = 2 } EntryType;

typedef struct {
    uint32_t magic;
    uint32_t version;
    uint32_t max_entries;
    uint32_t num_blocks;
    uint32_t block_size;
} Superblock;

typedef struct {
    uint8_t  used;                     /* 1 if slot holds a file/dir   */
    uint8_t  type;                     /* TYPE_FILE or TYPE_DIR        */
    char     name[MAX_NAME];
    int32_t  parent;                   /* index of parent directory    */
    uint32_t size;                     /* file size in bytes           */
    int32_t  blocks[MAX_FILE_BLOCKS];  /* data block indices or -1     */
} Entry;

typedef struct {
    Superblock sb;
    Entry      entries[MAX_ENTRIES];
    uint8_t    block_used[NUM_BLOCKS];
    char       data[NUM_BLOCKS][BLOCK_SIZE];
} Disk;

static Disk        disk;               /* in-memory copy of the disk   */
static int         cwd = ROOT;         /* current working directory    */
static const char *disk_path = "vdisk.bin";

/* =================================================================== */
/*                        Disk persistence                             */
/* =================================================================== */

/* Create a brand-new, empty file system containing only "/". */
static void format_disk(void)
{
    int i, b;

    memset(&disk, 0, sizeof(disk));
    disk.sb.magic       = DISK_MAGIC;
    disk.sb.version     = DISK_VERSION;
    disk.sb.max_entries = MAX_ENTRIES;
    disk.sb.num_blocks  = NUM_BLOCKS;
    disk.sb.block_size  = BLOCK_SIZE;

    for (i = 0; i < MAX_ENTRIES; i++)
        for (b = 0; b < MAX_FILE_BLOCKS; b++)
            disk.entries[i].blocks[b] = NO_BLOCK;

    disk.entries[ROOT].used   = 1;
    disk.entries[ROOT].type   = TYPE_DIR;
    disk.entries[ROOT].parent = ROOT;
    strcpy(disk.entries[ROOT].name, "/");
}

/* Write the in-memory disk to the host file. Returns 0 on success. */
static int save_disk(void)
{
    FILE *fp = fopen(disk_path, "wb");
    size_t written;

    if (fp == NULL) {
        perror("Error: cannot open virtual disk for writing");
        return -1;
    }
    written = fwrite(&disk, sizeof(disk), 1, fp);
    if (fclose(fp) != 0 || written != 1) {
        fprintf(stderr, "Error: failed to write virtual disk '%s'\n", disk_path);
        return -1;
    }
    return 0;
}

/* Load the disk from the host file, or create a new one. */
static void load_disk(void)
{
    FILE *fp = fopen(disk_path, "rb");
    size_t got;

    if (fp == NULL) {
        format_disk();
        if (save_disk() == 0)
            printf("No virtual disk found. Created new disk '%s'.\n", disk_path);
        return;
    }

    got = fread(&disk, sizeof(disk), 1, fp);
    fclose(fp);

    if (got != 1 ||
        disk.sb.magic != DISK_MAGIC || disk.sb.version != DISK_VERSION ||
        disk.sb.max_entries != MAX_ENTRIES || disk.sb.num_blocks != NUM_BLOCKS ||
        disk.sb.block_size != BLOCK_SIZE) {
        printf("Virtual disk '%s' is missing or corrupt. Formatting a new disk.\n",
               disk_path);
        format_disk();
        save_disk();
    }
}

/* =================================================================== */
/*                     Block and entry management                      */
/* =================================================================== */

static int count_free_blocks(void)
{
    int i, n = 0;
    for (i = 0; i < NUM_BLOCKS; i++)
        if (!disk.block_used[i])
            n++;
    return n;
}

static int blocks_needed(size_t size)
{
    return (int)((size + BLOCK_SIZE - 1) / BLOCK_SIZE);
}

static int file_block_count(const Entry *e)
{
    int i, n = 0;
    for (i = 0; i < MAX_FILE_BLOCKS; i++)
        if (e->blocks[i] != NO_BLOCK)
            n++;
    return n;
}

/* Returns a free block index and marks it used, or -1 if disk is full. */
static int alloc_block(void)
{
    int i;
    for (i = 0; i < NUM_BLOCKS; i++) {
        if (!disk.block_used[i]) {
            disk.block_used[i] = 1;
            memset(disk.data[i], 0, BLOCK_SIZE);
            return i;
        }
    }
    return -1;
}

/* Release every data block owned by a file and set its size to 0. */
static void free_file_blocks(Entry *e)
{
    int i;
    for (i = 0; i < MAX_FILE_BLOCKS; i++) {
        if (e->blocks[i] != NO_BLOCK) {
            disk.block_used[e->blocks[i]] = 0;
            e->blocks[i] = NO_BLOCK;
        }
    }
    e->size = 0;
}

/* Returns an unused entry index, or -1 if the entry table is full. */
static int alloc_entry(void)
{
    int i;
    for (i = 1; i < MAX_ENTRIES; i++)
        if (!disk.entries[i].used)
            return i;
    return -1;
}

/* Fully clear an entry slot (blocks must already be freed). */
static void release_entry(int idx)
{
    int b;
    memset(&disk.entries[idx], 0, sizeof(Entry));
    for (b = 0; b < MAX_FILE_BLOCKS; b++)
        disk.entries[idx].blocks[b] = NO_BLOCK;
}

/* Create a new entry under `parent`. Returns index or -1 (table full). */
static int create_entry(int parent, const char *name, EntryType type)
{
    int idx = alloc_entry();
    if (idx < 0)
        return -1;
    release_entry(idx);
    disk.entries[idx].used   = 1;
    disk.entries[idx].type   = (uint8_t)type;
    disk.entries[idx].parent = parent;
    disk.entries[idx].size   = 0;
    strncpy(disk.entries[idx].name, name, MAX_NAME - 1);
    disk.entries[idx].name[MAX_NAME - 1] = '\0';
    return idx;
}

/*
 * Replace a file's contents with `len` bytes from `buf`.
 * The old contents are kept if the new data does not fit.
 * Returns 0 on success, -1 on error (message already printed).
 */
static int write_file_data(int idx, const char *buf, size_t len)
{
    Entry *e = &disk.entries[idx];
    int need, available, i;
    size_t off = 0;

    if (len > MAX_FILE_SIZE) {
        printf("Error: File Too Large (max %d bytes per file)\n", MAX_FILE_SIZE);
        return -1;
    }

    need      = blocks_needed(len);
    available = count_free_blocks() + file_block_count(e);
    if (need > available) {
        printf("Error: Disk Full (need %d blocks, %d available)\n", need, available);
        return -1;
    }

    free_file_blocks(e);
    for (i = 0; i < need; i++) {
        size_t chunk = len - off;
        if (chunk > BLOCK_SIZE)
            chunk = BLOCK_SIZE;
        e->blocks[i] = alloc_block();          /* cannot fail: checked above */
        memcpy(disk.data[e->blocks[i]], buf + off, chunk);
        off += chunk;
    }
    e->size = (uint32_t)len;
    return 0;
}

/* Copy a file's contents into `buf` (must hold MAX_FILE_SIZE bytes). */
static size_t read_file_data(int idx, char *buf)
{
    const Entry *e = &disk.entries[idx];
    size_t off = 0;
    int i;

    for (i = 0; i < MAX_FILE_BLOCKS && off < e->size; i++) {
        size_t chunk = e->size - off;
        if (chunk > BLOCK_SIZE)
            chunk = BLOCK_SIZE;
        memcpy(buf + off, disk.data[e->blocks[i]], chunk);
        off += chunk;
    }
    return off;
}

/* =================================================================== */
/*                       Directory and path helpers                    */
/* =================================================================== */

static int is_dir(int idx)  { return disk.entries[idx].type == TYPE_DIR; }

/* Find a child named `name` inside directory `parent`. -1 if none. */
static int find_child(int parent, const char *name)
{
    int i;
    for (i = 1; i < MAX_ENTRIES; i++)
        if (disk.entries[i].used && disk.entries[i].parent == parent &&
            strcmp(disk.entries[i].name, name) == 0)
            return i;
    return -1;
}

static int has_children(int dir)
{
    int i;
    for (i = 1; i < MAX_ENTRIES; i++)
        if (disk.entries[i].used && disk.entries[i].parent == dir)
            return 1;
    return 0;
}

/* Returns 1 if `anc` is `node` itself or one of its ancestors. */
static int is_ancestor(int anc, int node)
{
    while (1) {
        if (node == anc)
            return 1;
        if (node == ROOT)
            return 0;
        node = disk.entries[node].parent;
    }
}

/* A valid name is non-empty, short enough, has no '/', and isn't . or .. */
static int valid_name(const char *name)
{
    size_t len = strlen(name);
    if (len == 0 || len >= MAX_NAME)
        return 0;
    if (strchr(name, '/') != NULL)
        return 0;
    if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0)
        return 0;
    return 1;
}

/*
 * Resolve an absolute ("/a/b") or relative ("a/../b") path.
 * Returns the entry index, or -1 if any component does not exist
 * or a non-final component is a file.
 */
static int resolve_path(const char *path)
{
    char buf[MAX_PATH];
    char *comp;
    int cur;

    if (path == NULL || path[0] == '\0')
        return -1;
    if (strlen(path) >= sizeof(buf))
        return -1;

    cur = (path[0] == '/') ? ROOT : cwd;
    strcpy(buf, path);

    for (comp = strtok(buf, "/"); comp != NULL;
         comp = strtok(NULL, "/")) {
        if (!is_dir(cur))
            return -1;                         /* can't descend into a file */
        if (strcmp(comp, ".") == 0)
            continue;
        if (strcmp(comp, "..") == 0) {
            cur = disk.entries[cur].parent;    /* root's parent is root */
            continue;
        }
        cur = find_child(cur, comp);
        if (cur < 0)
            return -1;
    }
    return cur;
}

/*
 * Split a path into (parent directory index, final name) for commands
 * that create something new. Returns 0 on success, or prints an error
 * and returns -1.
 */
static int split_path(const char *path, int *parent_out, char *name_out)
{
    char buf[MAX_PATH];
    char *slash;
    size_t len;
    int parent;

    if (strlen(path) >= sizeof(buf)) {
        printf("Error: path too long\n");
        return -1;
    }
    strcpy(buf, path);

    /* strip trailing slashes ("dir/" -> "dir") but keep a lone "/" */
    len = strlen(buf);
    while (len > 1 && buf[len - 1] == '/')
        buf[--len] = '\0';

    slash = strrchr(buf, '/');
    if (slash == NULL) {
        parent = cwd;
        slash  = buf - 1;                      /* name starts at buf[0] */
    } else if (slash == buf) {
        parent = ROOT;
    } else {
        *slash = '\0';
        parent = resolve_path(buf);
        if (parent < 0) {
            printf("Error: Directory Not Found: '%s'\n", buf);
            return -1;
        }
        if (!is_dir(parent)) {
            printf("Error: '%s' is not a directory\n", buf);
            return -1;
        }
    }

    if (!valid_name(slash + 1)) {
        printf("Error: invalid name '%s' (1-%d chars, no '/', not '.' or '..')\n",
               slash + 1, MAX_NAME - 1);
        return -1;
    }
    strcpy(name_out, slash + 1);
    *parent_out = parent;
    return 0;
}

/* Build the absolute path of an entry into `out` (size MAX_PATH). */
static void build_path(int idx, char *out)
{
    int chain[MAX_ENTRIES];
    int depth = 0, i;

    out[0] = '\0';
    if (idx == ROOT) {
        strcpy(out, "/");
        return;
    }
    while (idx != ROOT && depth < MAX_ENTRIES) {
        chain[depth++] = idx;
        idx = disk.entries[idx].parent;
    }
    for (i = depth - 1; i >= 0; i--) {
        strncat(out, "/", MAX_PATH - strlen(out) - 1);
        strncat(out, disk.entries[chain[i]].name, MAX_PATH - strlen(out) - 1);
    }
}

/* =================================================================== */
/*                         Command handlers                            */
/*   Each returns 1 if the file system was modified (needs saving).    */
/* =================================================================== */

static int cmd_mkdir(int argc, char **argv)
{
    int i, parent, changed = 0;
    char name[MAX_NAME];

    if (argc < 2) {
        printf("Usage: mkdir [dirname]\n");
        return 0;
    }
    for (i = 1; i < argc; i++) {
        if (split_path(argv[i], &parent, name) < 0)
            continue;
        if (find_child(parent, name) >= 0) {
            printf("Error: '%s' already exists\n", argv[i]);
            continue;
        }
        if (create_entry(parent, name, TYPE_DIR) < 0) {
            printf("Error: Disk Full (no free directory entries)\n");
            continue;
        }
        changed = 1;
    }
    return changed;
}

static int cmd_touch(int argc, char **argv)
{
    int i, parent, existing, changed = 0;
    char name[MAX_NAME];

    if (argc < 2) {
        printf("Usage: touch [filename]\n");
        return 0;
    }
    for (i = 1; i < argc; i++) {
        if (split_path(argv[i], &parent, name) < 0)
            continue;
        existing = find_child(parent, name);
        if (existing >= 0) {
            if (is_dir(existing))
                printf("Error: '%s' is a directory\n", argv[i]);
            continue;                          /* existing file: no-op */
        }
        if (create_entry(parent, name, TYPE_FILE) < 0) {
            printf("Error: Disk Full (no free directory entries)\n");
            continue;
        }
        changed = 1;
    }
    return changed;
}

static int cmp_by_name(const void *a, const void *b)
{
    int ia = *(const int *)a, ib = *(const int *)b;
    return strcmp(disk.entries[ia].name, disk.entries[ib].name);
}

static void print_entry(int idx)
{
    const Entry *e = &disk.entries[idx];
    if (e->type == TYPE_DIR)
        printf("\"%s\" <DIR>\n", e->name);
    else
        printf("\"%s\" (%u bytes)\n", e->name, (unsigned)e->size);
}

static int cmd_ls(int argc, char **argv)
{
    int target = cwd, list[MAX_ENTRIES], n = 0, i;

    if (argc > 1) {
        target = resolve_path(argv[1]);
        if (target < 0) {
            printf("Error: File Not Found: '%s'\n", argv[1]);
            return 0;
        }
        if (!is_dir(target)) {
            print_entry(target);
            return 0;
        }
    }

    for (i = 1; i < MAX_ENTRIES; i++)
        if (disk.entries[i].used && disk.entries[i].parent == target)
            list[n++] = i;

    qsort(list, (size_t)n, sizeof(int), cmp_by_name);
    for (i = 0; i < n; i++)
        print_entry(list[i]);
    return 0;
}

static int cmd_cd(int argc, char **argv)
{
    int target;

    if (argc < 2) {                            /* plain `cd` goes to root */
        cwd = ROOT;
        return 0;
    }
    target = resolve_path(argv[1]);
    if (target < 0) {
        printf("Error: Directory Not Found: '%s'\n", argv[1]);
        return 0;
    }
    if (!is_dir(target)) {
        printf("Error: '%s' is not a directory\n", argv[1]);
        return 0;
    }
    cwd = target;
    return 0;
}

static int cmd_pwd(void)
{
    char path[MAX_PATH];
    build_path(cwd, path);
    printf("%s\n", path);
    return 0;
}

static int cmd_rm(int argc, char **argv)
{
    int i, target, changed = 0;

    if (argc < 2) {
        printf("Usage: rm [name]\n");
        return 0;
    }
    for (i = 1; i < argc; i++) {
        target = resolve_path(argv[i]);
        if (target < 0) {
            printf("Error: File Not Found: '%s'\n", argv[i]);
            continue;
        }
        if (target == ROOT) {
            printf("Error: cannot remove the root directory\n");
            continue;
        }
        if (is_dir(target)) {
            if (has_children(target)) {
                printf("Error: Directory Not Empty: '%s'\n", argv[i]);
                continue;
            }
            if (is_ancestor(target, cwd)) {
                printf("Error: cannot remove the current directory\n");
                continue;
            }
        } else {
            free_file_blocks(&disk.entries[target]);
        }
        release_entry(target);
        changed = 1;
    }
    return changed;
}

static int cmd_write(int argc, char **argv)
{
    char text[MAX_LINE];
    int target, i;

    if (argc < 3) {
        printf("Usage: write [filename] \"text\"\n");
        return 0;
    }
    target = resolve_path(argv[1]);
    if (target < 0) {
        printf("Error: File Not Found: '%s' (use touch to create it)\n", argv[1]);
        return 0;
    }
    if (is_dir(target)) {
        printf("Error: '%s' is a directory\n", argv[1]);
        return 0;
    }

    /* join remaining tokens so unquoted text still works */
    text[0] = '\0';
    for (i = 2; i < argc; i++) {
        if (i > 2)
            strncat(text, " ", sizeof(text) - strlen(text) - 1);
        strncat(text, argv[i], sizeof(text) - strlen(text) - 1);
    }

    return write_file_data(target, text, strlen(text)) == 0;
}

static int cmd_read(int argc, char **argv)
{
    static char buf[MAX_FILE_SIZE];
    int target;
    size_t len;

    if (argc < 2) {
        printf("Usage: read [filename]\n");
        return 0;
    }
    target = resolve_path(argv[1]);
    if (target < 0) {
        printf("Error: File Not Found: '%s'\n", argv[1]);
        return 0;
    }
    if (is_dir(target)) {
        printf("Error: '%s' is a directory\n", argv[1]);
        return 0;
    }
    len = read_file_data(target, buf);
    fwrite(buf, 1, len, stdout);
    printf("\n");
    return 0;
}

static int cmd_cp(int argc, char **argv)
{
    static char buf[MAX_FILE_SIZE];
    char name[MAX_NAME];
    int src, dest, parent, created = 0;
    size_t len;

    if (argc < 3) {
        printf("Usage: cp [src] [dest]\n");
        return 0;
    }
    src = resolve_path(argv[1]);
    if (src < 0) {
        printf("Error: File Not Found: '%s'\n", argv[1]);
        return 0;
    }
    if (is_dir(src)) {
        printf("Error: '%s' is a directory (cp copies files only)\n", argv[1]);
        return 0;
    }

    /* figure out where the copy goes */
    dest = resolve_path(argv[2]);
    if (dest >= 0 && is_dir(dest)) {
        parent = dest;                         /* copy into directory */
        strcpy(name, disk.entries[src].name);
        dest = find_child(parent, name);
    } else if (dest < 0) {
        if (split_path(argv[2], &parent, name) < 0)
            return 0;
    }

    if (dest == src) {
        printf("Error: '%s' and '%s' are the same file\n", argv[1], argv[2]);
        return 0;
    }
    if (dest >= 0 && is_dir(dest)) {
        printf("Error: '%s' already exists as a directory\n", name);
        return 0;
    }

    if (dest < 0) {                            /* need a new entry */
        dest = create_entry(parent, name, TYPE_FILE);
        if (dest < 0) {
            printf("Error: Disk Full (no free directory entries)\n");
            return 0;
        }
        created = 1;
    }

    len = read_file_data(src, buf);
    if (write_file_data(dest, buf, len) < 0) {
        if (created)
            release_entry(dest);               /* undo the new entry */
        return 0;
    }
    return 1;
}

static int cmd_mv(int argc, char **argv)
{
    char name[MAX_NAME];
    int src, dest, parent, existing;

    if (argc < 3) {
        printf("Usage: mv [src] [dest]\n");
        return 0;
    }
    src = resolve_path(argv[1]);
    if (src < 0) {
        printf("Error: File Not Found: '%s'\n", argv[1]);
        return 0;
    }
    if (src == ROOT) {
        printf("Error: cannot move the root directory\n");
        return 0;
    }

    dest = resolve_path(argv[2]);
    if (dest >= 0 && is_dir(dest)) {           /* move into directory */
        parent = dest;
        strcpy(name, disk.entries[src].name);
    } else if (dest >= 0) {                    /* dest is an existing file */
        parent = disk.entries[dest].parent;
        strcpy(name, disk.entries[dest].name);
    } else {                                   /* rename / move to new name */
        if (split_path(argv[2], &parent, name) < 0)
            return 0;
    }

    if (is_dir(src) && is_ancestor(src, parent)) {
        printf("Error: cannot move a directory into itself\n");
        return 0;
    }

    existing = find_child(parent, name);
    if (existing == src)
        return 0;                              /* nothing to do */
    if (existing >= 0) {
        if (is_dir(existing) || is_dir(src)) {
            printf("Error: '%s' already exists\n", name);
            return 0;
        }
        free_file_blocks(&disk.entries[existing]);   /* overwrite file */
        release_entry(existing);
    }

    disk.entries[src].parent = parent;
    strcpy(disk.entries[src].name, name);
    return 1;
}

static int cmd_help(void)
{
    printf("Commands:\n"
           "  mkdir [dirname]          create a directory\n"
           "  touch [filename]         create an empty file\n"
           "  ls [path]                list directory contents\n"
           "  cd [path]                change directory (no arg = /)\n"
           "  pwd                      print current path\n"
           "  rm [name]                remove a file or empty directory\n"
           "  write [filename] \"text\"  replace a file's contents\n"
           "  read [filename]          print a file's contents\n"
           "  cp [src] [dest]          copy a file\n"
           "  mv [src] [dest]          move or rename a file/directory\n"
           "  df                       show disk usage\n"
           "  exit                     save and quit\n"
           "Use quotes for names with spaces: mkdir \"OS Project\"\n");
    return 0;
}

static int cmd_df(void)
{
    int i, used_entries = 0, free_blocks = count_free_blocks();
    for (i = 0; i < MAX_ENTRIES; i++)
        if (disk.entries[i].used)
            used_entries++;
    printf("Entries: %d/%d used\n", used_entries, MAX_ENTRIES);
    printf("Blocks : %d/%d used (%d bytes free, block size %d)\n",
           NUM_BLOCKS - free_blocks, NUM_BLOCKS,
           free_blocks * BLOCK_SIZE, BLOCK_SIZE);
    return 0;
}

/* =================================================================== */
/*                         Input parsing                               */
/* =================================================================== */

/*
 * Split a command line into tokens. Double quotes group words with
 * spaces into one token ("OS Project"); "" yields an empty token.
 * Tokens are written into `store`, which must be as large as `line`.
 * Returns the token count, or -1 on an unterminated quote.
 */
static int tokenize(const char *line, char *store, char **tokens, int max)
{
    int count = 0, in_quote = 0, started = 0;
    const char *p = line;
    char *out = store;

    for (;; p++) {
        char c = *p;
        int at_end = (c == '\0');

        if (!at_end && c == '"') {
            in_quote = !in_quote;
            if (!started) {
                if (count >= max)
                    return count;
                tokens[count++] = out;
                started = 1;
            }
            continue;
        }

        if (at_end || (!in_quote && (c == ' ' || c == '\t'))) {
            if (started) {
                *out++ = '\0';
                started = 0;
            }
            if (at_end)
                break;
            continue;
        }

        if (!started) {
            if (count >= max)
                return count;
            tokens[count++] = out;
            started = 1;
        }
        *out++ = c;
    }
    return in_quote ? -1 : count;
}

/* =================================================================== */
/*                              Main loop                              */
/* =================================================================== */

static void print_prompt(void)
{
    char path[MAX_PATH];
    if (cwd == ROOT) {
        printf("os_shell> ");
    } else {
        build_path(cwd, path);
        printf("os_shell%s> ", path);
    }
    fflush(stdout);
}

int main(int argc, char **argv)
{
    static char line[MAX_LINE];
    static char store[MAX_LINE];
    char *tok[MAX_TOKENS];
    int ntok, changed;

    if (argc > 1)
        disk_path = argv[1];

    load_disk();

    while (1) {
        size_t len;

        print_prompt();
        if (fgets(line, sizeof(line), stdin) == NULL) {   /* EOF / Ctrl+D */
            printf("\nSaving virtual file system ... ");
            printf(save_disk() == 0 ? "Done.\n" : "Failed.\n");
            break;
        }

        len = strlen(line);
        if (len > 0 && line[len - 1] != '\n' && !feof(stdin)) {
            int ch;
            while ((ch = getchar()) != '\n' && ch != EOF)
                ;                              /* discard rest of long line */
            printf("Error: input line too long (max %d chars)\n", MAX_LINE - 2);
            continue;
        }
        line[strcspn(line, "\r\n")] = '\0';

        ntok = tokenize(line, store, tok, MAX_TOKENS);
        if (ntok < 0) {
            printf("Error: missing closing quote\n");
            continue;
        }
        if (ntok == 0)
            continue;

        changed = 0;
        if      (strcmp(tok[0], "mkdir") == 0) changed = cmd_mkdir(ntok, tok);
        else if (strcmp(tok[0], "touch") == 0) changed = cmd_touch(ntok, tok);
        else if (strcmp(tok[0], "ls")    == 0) changed = cmd_ls(ntok, tok);
        else if (strcmp(tok[0], "cd")    == 0) changed = cmd_cd(ntok, tok);
        else if (strcmp(tok[0], "pwd")   == 0) changed = cmd_pwd();
        else if (strcmp(tok[0], "rm")    == 0) changed = cmd_rm(ntok, tok);
        else if (strcmp(tok[0], "write") == 0) changed = cmd_write(ntok, tok);
        else if (strcmp(tok[0], "read")  == 0) changed = cmd_read(ntok, tok);
        else if (strcmp(tok[0], "cp")    == 0) changed = cmd_cp(ntok, tok);
        else if (strcmp(tok[0], "mv")    == 0) changed = cmd_mv(ntok, tok);
        else if (strcmp(tok[0], "df")    == 0) changed = cmd_df();
        else if (strcmp(tok[0], "help")  == 0) changed = cmd_help();
        else if (strcmp(tok[0], "exit")  == 0) {
            printf("Saving virtual file system ... ");
            printf(save_disk() == 0 ? "Done.\n" : "Failed.\n");
            break;
        } else {
            printf("Error: unknown command '%s' (type 'help')\n", tok[0]);
        }

        if (changed && save_disk() != 0)
            printf("Warning: changes could not be saved to disk\n");
    }
    return 0;
}