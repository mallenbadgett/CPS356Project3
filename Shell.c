/*
 * os_shell.c - Shell Simulator with File System Persistence
 * CPS 356 Operating Systems - Project 3
 *
 * The whole file system is stored inside ONE binary file: vdisk.bin
 *
 * Virtual disk layout (one struct, saved/loaded with one fwrite/fread):
 *   [ magic number | entry table | block bitmap | data blocks ]
 *
 *  - Each file or directory is one "entry" (like an inode).
 *  - Each entry stores the index of its parent directory.
 *    A directory's contents = every entry whose parent is that directory.
 *  - File text is stored in fixed-size data blocks.
 *  - Entry 0 is always the root directory "/".
 *
 * Compile:  gcc os_shell.c -o os_shell
 * Run:      ./os_shell
 */

#include <stdio.h>
#include <string.h>

/* ---------- Disk settings ---------- */
#define DISK_FILE       "vdisk.bin"
#define MAGIC           356           /* marks a valid disk file          */
#define MAX_ENTRIES     64            /* max files + directories          */
#define NUM_BLOCKS      128           /* number of data blocks            */
#define BLOCK_SIZE      256           /* bytes per block                  */
#define BLOCKS_PER_FILE 8             /* max blocks one file can use      */
#define MAX_FILE_SIZE   (BLOCKS_PER_FILE * BLOCK_SIZE)   /* 2048 bytes    */
#define MAX_NAME        32

#define ROOT     0
#define UNUSED   0                    /* entry types */
#define T_FILE   1
#define T_DIR    2

#define MAX_LINE 4096
#define MAX_ARGS 8

/* ---------- Data structures ---------- */
typedef struct {
    int  type;                        /* UNUSED, T_FILE or T_DIR          */
    char name[MAX_NAME];
    int  parent;                      /* index of parent directory        */
    int  size;                        /* file size in bytes               */
    int  blocks[BLOCKS_PER_FILE];     /* block numbers, -1 = not used     */
} Entry;

typedef struct {
    int   magic;
    Entry entries[MAX_ENTRIES];
    int   block_used[NUM_BLOCKS];     /* bitmap: 1 = used, 0 = free       */
    char  data[NUM_BLOCKS][BLOCK_SIZE];
} Disk;

Disk disk;                            /* in-memory copy of the disk       */
int  cwd = ROOT;                      /* current working directory        */

/* ================= Disk persistence ================= */

void clear_entry(int i)
{
    int b;
    memset(&disk.entries[i], 0, sizeof(Entry));
    for (b = 0; b < BLOCKS_PER_FILE; b++)
        disk.entries[i].blocks[b] = -1;
}

/* Make a new empty disk that only contains "/" */
void format_disk(void)
{
    int i;
    memset(&disk, 0, sizeof(Disk));
    disk.magic = MAGIC;
    for (i = 0; i < MAX_ENTRIES; i++)
        clear_entry(i);

    disk.entries[ROOT].type = T_DIR;
    disk.entries[ROOT].parent = ROOT;      /* root's parent is itself */
    strcpy(disk.entries[ROOT].name, "/");
}

void save_disk(void)
{
    FILE *fp = fopen(DISK_FILE, "wb");
    if (fp == NULL) {
        printf("Error: could not save virtual disk\n");
        return;
    }
    fwrite(&disk, sizeof(Disk), 1, fp);
    fclose(fp);
}

void load_disk(void)
{
    FILE *fp = fopen(DISK_FILE, "rb");
    if (fp == NULL) {                      /* first run: no disk yet */
        format_disk();
        save_disk();
        printf("Created new virtual disk '%s'.\n", DISK_FILE);
        return;
    }
    if (fread(&disk, sizeof(Disk), 1, fp) != 1 || disk.magic != MAGIC) {
        printf("Virtual disk is invalid. Formatting a new one.\n");
        format_disk();
        save_disk();
    }
    fclose(fp);
}

/* ================= Helpers ================= */

/* Find an entry named `name` inside directory `dir`. Returns index or -1. */
int find_child(int dir, const char *name)
{
    int i;
    for (i = 1; i < MAX_ENTRIES; i++)
        if (disk.entries[i].type != UNUSED &&
            disk.entries[i].parent == dir &&
            strcmp(disk.entries[i].name, name) == 0)
            return i;
    return -1;
}

/* Returns 1 if directory `dir` has anything inside it. */
int has_children(int dir)
{
    int i;
    for (i = 1; i < MAX_ENTRIES; i++)
        if (disk.entries[i].type != UNUSED && disk.entries[i].parent == dir)
            return 1;
    return 0;
}

/* Returns 1 if `node` is `dir` or is somewhere inside `dir`. */
int is_inside(int node, int dir)
{
    while (node != ROOT) {
        if (node == dir)
            return 1;
        node = disk.entries[node].parent;
    }
    return dir == ROOT;
}

/*
 * Turn a path into an entry index. Works with:
 *   "/"  "name"  "a/b"  "/a/b"  ".."  "../x"  "."
 * Returns -1 if something along the way does not exist.
 */
int resolve_path(const char *path)
{
    char copy[MAX_LINE];
    char *part;
    int cur = (path[0] == '/') ? ROOT : cwd;

    strncpy(copy, path, MAX_LINE - 1);
    copy[MAX_LINE - 1] = '\0';

    part = strtok(copy, "/");
    while (part != NULL) {
        if (disk.entries[cur].type != T_DIR)
            return -1;                     /* can't go inside a file */
        if (strcmp(part, "..") == 0)
            cur = disk.entries[cur].parent;
        else if (strcmp(part, ".") != 0) {
            cur = find_child(cur, part);
            if (cur < 0)
                return -1;
        }
        part = strtok(NULL, "/");
    }
    return cur;
}

/* Build the full path of an entry, e.g. "/OS Project/docs" */
void build_path(int idx, char *out)
{
    if (idx == ROOT) {
        out[0] = '\0';
        return;
    }
    build_path(disk.entries[idx].parent, out);   /* parent's path first */
    strcat(out, "/");
    strcat(out, disk.entries[idx].name);
}

/* A name must be 1-31 chars, have no '/', and not be "." or ".." */
int valid_name(const char *name)
{
    int len = strlen(name);
    if (len == 0 || len >= MAX_NAME || strchr(name, '/') != NULL)
        return 0;
    if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0)
        return 0;
    return 1;
}

/* Create a new file or directory in `dir`. Returns index or -1. */
int create_entry(int dir, const char *name, int type)
{
    int i;
    if (!valid_name(name)) {
        printf("Error: invalid name '%s'\n", name);
        return -1;
    }
    if (find_child(dir, name) >= 0) {
        printf("Error: '%s' already exists\n", name);
        return -1;
    }
    for (i = 1; i < MAX_ENTRIES; i++) {
        if (disk.entries[i].type == UNUSED) {
            clear_entry(i);
            disk.entries[i].type = type;
            disk.entries[i].parent = dir;
            strcpy(disk.entries[i].name, name);
            return i;
        }
    }
    printf("Error: Disk Full (no free entries)\n");
    return -1;
}

/* ================= Block management ================= */

int count_free_blocks(void)
{
    int i, count = 0;
    for (i = 0; i < NUM_BLOCKS; i++)
        if (disk.block_used[i] == 0)
            count++;
    return count;
}

/* Give back all blocks a file is using. */
void free_blocks(int idx)
{
    int b;
    Entry *e = &disk.entries[idx];
    for (b = 0; b < BLOCKS_PER_FILE; b++) {
        if (e->blocks[b] != -1) {
            disk.block_used[e->blocks[b]] = 0;
            e->blocks[b] = -1;
        }
    }
    e->size = 0;
}

/* Count how many blocks a file is currently using. */
int blocks_owned(int idx)
{
    int b, count = 0;
    for (b = 0; b < BLOCKS_PER_FILE; b++)
        if (disk.entries[idx].blocks[b] != -1)
            count++;
    return count;
}

/*
 * Replace a file's contents with `text`.
 * We check for space FIRST so a failed write keeps the old contents.
 */
int write_data(int idx, const char *text, int len)
{
    int needed = (len + BLOCK_SIZE - 1) / BLOCK_SIZE;   /* round up */
    int b, i, offset = 0;

    if (len > MAX_FILE_SIZE) {
        printf("Error: File Too Large (max %d bytes)\n", MAX_FILE_SIZE);
        return -1;
    }
    if (needed > count_free_blocks() + blocks_owned(idx)) {
        printf("Error: Disk Full\n");
        return -1;
    }

    free_blocks(idx);
    for (b = 0; b < needed; b++) {
        /* find a free block */
        for (i = 0; i < NUM_BLOCKS; i++)
            if (disk.block_used[i] == 0)
                break;
        disk.block_used[i] = 1;
        disk.entries[idx].blocks[b] = i;

        /* copy up to one block of text into it */
        int chunk = len - offset;
        if (chunk > BLOCK_SIZE)
            chunk = BLOCK_SIZE;
        memcpy(disk.data[i], text + offset, chunk);
        offset += chunk;
    }
    disk.entries[idx].size = len;
    return 0;
}

/* Copy a file's contents into `out`. Returns number of bytes. */
int read_data(int idx, char *out)
{
    Entry *e = &disk.entries[idx];
    int b, offset = 0;
    for (b = 0; b < BLOCKS_PER_FILE && offset < e->size; b++) {
        int chunk = e->size - offset;
        if (chunk > BLOCK_SIZE)
            chunk = BLOCK_SIZE;
        memcpy(out + offset, disk.data[e->blocks[b]], chunk);
        offset += chunk;
    }
    return offset;
}

/* ================= Commands ================= */
/* Each command returns 1 if it changed the disk (so we save). */

int cmd_mkdir(char *name)
{
    return create_entry(cwd, name, T_DIR) >= 0;
}

int cmd_touch(char *name)
{
    int idx = find_child(cwd, name);
    if (idx >= 0 && disk.entries[idx].type == T_FILE)
        return 0;                          /* file already exists: do nothing */
    return create_entry(cwd, name, T_FILE) >= 0;
}

void cmd_ls(void)
{
    int i;
    for (i = 1; i < MAX_ENTRIES; i++) {
        Entry *e = &disk.entries[i];
        if (e->type == UNUSED || e->parent != cwd)
            continue;
        if (e->type == T_DIR)
            printf("\"%s\" <DIR>\n", e->name);
        else
            printf("\"%s\" (%d bytes)\n", e->name, e->size);
    }
}

void cmd_cd(char *path)
{
    int idx = resolve_path(path);
    if (idx < 0)
        printf("Error: Directory Not Found: '%s'\n", path);
    else if (disk.entries[idx].type != T_DIR)
        printf("Error: '%s' is not a directory\n", path);
    else
        cwd = idx;
}

void cmd_pwd(void)
{
    char path[MAX_LINE];
    build_path(cwd, path);
    printf("%s\n", cwd == ROOT ? "/" : path);
}

int cmd_rm(char *path)
{
    int idx = resolve_path(path);
    if (idx < 0) {
        printf("Error: File Not Found: '%s'\n", path);
        return 0;
    }
    if (idx == ROOT || is_inside(cwd, idx)) {
        printf("Error: cannot remove root or the current directory\n");
        return 0;
    }
    if (disk.entries[idx].type == T_DIR && has_children(idx)) {
        printf("Error: Directory Not Empty: '%s'\n", path);
        return 0;
    }
    free_blocks(idx);
    clear_entry(idx);
    return 1;
}

int cmd_write(char *path, char *text)
{
    int idx = resolve_path(path);
    if (idx < 0) {
        printf("Error: File Not Found: '%s' (use touch first)\n", path);
        return 0;
    }
    if (disk.entries[idx].type != T_FILE) {
        printf("Error: '%s' is a directory\n", path);
        return 0;
    }
    return write_data(idx, text, strlen(text)) == 0;
}

void cmd_read(char *path)
{
    char buf[MAX_FILE_SIZE + 1];
    int idx = resolve_path(path), len;
    if (idx < 0) {
        printf("Error: File Not Found: '%s'\n", path);
        return;
    }
    if (disk.entries[idx].type != T_FILE) {
        printf("Error: '%s' is a directory\n", path);
        return;
    }
    len = read_data(idx, buf);
    buf[len] = '\0';
    printf("%s\n", buf);
}

/* cp file newname   OR   cp file somedir */
int cmd_cp(char *src_path, char *dest_path)
{
    char buf[MAX_FILE_SIZE];
    int src = resolve_path(src_path);
    int dest = resolve_path(dest_path);
    int new_idx, len;

    if (src < 0) {
        printf("Error: File Not Found: '%s'\n", src_path);
        return 0;
    }
    if (disk.entries[src].type != T_FILE) {
        printf("Error: cp only copies files\n");
        return 0;
    }

    if (dest >= 0 && disk.entries[dest].type == T_DIR)
        new_idx = create_entry(dest, disk.entries[src].name, T_FILE);
    else
        new_idx = create_entry(cwd, dest_path, T_FILE);
    if (new_idx < 0)
        return 0;

    len = read_data(src, buf);
    if (write_data(new_idx, buf, len) < 0) {
        clear_entry(new_idx);              /* undo: not enough space */
        return 0;
    }
    return 1;
}

/* mv item newname   OR   mv item somedir */
int cmd_mv(char *src_path, char *dest_path)
{
    int src = resolve_path(src_path);
    int dest = resolve_path(dest_path);

    if (src < 0) {
        printf("Error: File Not Found: '%s'\n", src_path);
        return 0;
    }
    if (src == ROOT) {
        printf("Error: cannot move root\n");
        return 0;
    }

    if (dest >= 0 && disk.entries[dest].type == T_DIR) {
        /* move into a directory */
        if (is_inside(dest, src)) {
            printf("Error: cannot move a directory into itself\n");
            return 0;
        }
        if (find_child(dest, disk.entries[src].name) >= 0) {
            printf("Error: '%s' already exists there\n", disk.entries[src].name);
            return 0;
        }
        disk.entries[src].parent = dest;
    } else {
        /* rename in the same directory */
        if (!valid_name(dest_path)) {
            printf("Error: invalid name '%s'\n", dest_path);
            return 0;
        }
        if (find_child(disk.entries[src].parent, dest_path) >= 0) {
            printf("Error: '%s' already exists\n", dest_path);
            return 0;
        }
        strcpy(disk.entries[src].name, dest_path);
    }
    return 1;
}

/* ================= Input parsing ================= */

/*
 * Split a line into words. Text inside double quotes is one word,
 * so  mkdir "OS Project"  gives  ["mkdir", "OS Project"].
 */
int parse(char *line, char *args[])
{
    int n = 0;
    char *p = line;

    while (*p != '\0' && n < MAX_ARGS) {
        while (*p == ' ' || *p == '\t')    /* skip spaces */
            p++;
        if (*p == '\0')
            break;

        if (*p == '"') {                   /* quoted word */
            p++;
            args[n++] = p;
            while (*p != '\0' && *p != '"')
                p++;
        } else {                           /* normal word */
            args[n++] = p;
            while (*p != '\0' && *p != ' ' && *p != '\t')
                p++;
        }
        if (*p != '\0')
            *p++ = '\0';                   /* end the word */
    }
    return n;
}

/* ================= Main loop ================= */

int main(void)
{
    char line[MAX_LINE];
    char path[MAX_LINE];
    char *args[MAX_ARGS];
    int argc, changed;

    load_disk();

    while (1) {
        /* prompt: os_shell> or os_shell/OS Project> */
        build_path(cwd, path);
        printf("os_shell%s> ", path);
        fflush(stdout);

        if (fgets(line, sizeof(line), stdin) == NULL)
            break;                         /* Ctrl+D: save and quit */
        line[strcspn(line, "\r\n")] = '\0';

        argc = parse(line, args);
        if (argc == 0)
            continue;

        changed = 0;
        if (strcmp(args[0], "exit") == 0)
            break;
        else if (strcmp(args[0], "ls") == 0)
            cmd_ls();
        else if (strcmp(args[0], "pwd") == 0)
            cmd_pwd();
        else if (strcmp(args[0], "mkdir") == 0 && argc == 2)
            changed = cmd_mkdir(args[1]);
        else if (strcmp(args[0], "touch") == 0 && argc == 2)
            changed = cmd_touch(args[1]);
        else if (strcmp(args[0], "cd") == 0 && argc == 2)
            cmd_cd(args[1]);
        else if (strcmp(args[0], "rm") == 0 && argc == 2)
            changed = cmd_rm(args[1]);
        else if (strcmp(args[0], "read") == 0 && argc == 2)
            cmd_read(args[1]);
        else if (strcmp(args[0], "write") == 0 && argc == 3)
            changed = cmd_write(args[1], args[2]);
        else if (strcmp(args[0], "cp") == 0 && argc == 3)
            changed = cmd_cp(args[1], args[2]);
        else if (strcmp(args[0], "mv") == 0 && argc == 3)
            changed = cmd_mv(args[1], args[2]);
        else
            printf("Error: unknown command or wrong arguments: '%s'\n"
                   "  (put names/text with spaces in \"quotes\")\n", args[0]);

        if (changed)
            save_disk();                   /* save after every change */
    }

    printf("Saving virtual file system ... ");
    save_disk();
    printf("Done.\n");
    return 0;
}