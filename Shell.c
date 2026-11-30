/*
 * CPS 356 - Operating Systems - Project 3
 * Shell Simulator with File System Persistence
 *
 * The whole file system is stored in ONE file on the host: vdisk.bin
 * It follows the simple file system from the Persistence lectures:
 *
 *    | Superblock | inode bitmap | data bitmap | inode table | data blocks |
 *
 *  - Every file and directory is an inode (type, size, links, pointers).
 *  - A directory is a list of (name, inode number) pairs.
 *    Every directory has "." (itself) and ".." (its parent).
 *  - The bitmaps say which inodes and data blocks are used (1) or free (0).
 *
 * Compile:  gcc os_shell.c -o os_shell
 * Run:      ./os_shell
 */

#include <stdio.h>      // printf, perror, rename
#include <string.h>     // strcmp, strcpy, strlen, memset, memcpy
#include <fcntl.h>      // open() and O_CREAT, O_WRONLY, O_TRUNC, O_RDONLY
#include <unistd.h>     // read(), write(), close(), fsync()

#define DISK_FILE   "vdisk.bin"
#define TEMP_FILE   "vdisk.tmp"
#define MAGIC       356            // marks a valid disk

#define BLOCK_SIZE  512            // size of one data block (one sector)
#define NUM_INODES  64             // max number of files + directories
#define NUM_BLOCKS  128            // number of data blocks
#define NUM_DIRECT  12             // direct pointers in each inode
#define MAX_FILE_SIZE (NUM_DIRECT * BLOCK_SIZE)   // 6144 bytes
#define MAX_NAME    28             // max name length (with '\0')

#define ROOT        0              // inode 0 is the root directory "/"
#define FREE        0              // inode types
#define FILE_TYPE   1
#define DIR_TYPE    2

#define MAX_LINE    8192
#define MAX_ARGS    4

/* ---------------- On-disk structures ---------------- */

struct superblock {
    int magic;
    int num_inodes;
    int num_blocks;
    int block_size;
};

struct inode {
    int type;                   // FREE, FILE_TYPE or DIR_TYPE
    int size;                   // size in bytes
    int links;                  // number of names that point to this inode
    int blocks[NUM_DIRECT];     // data block numbers (-1 = not used)
};

struct dir_entry {
    int  inum;                  // inode number (-1 = empty slot)
    char name[MAX_NAME];
};

// each directory uses ONE data block: 512 / 32 = 16 entries
#define ENTRIES_PER_DIR (BLOCK_SIZE / (int)sizeof(struct dir_entry))

struct disk {
    struct superblock sb;
    char inode_bitmap[NUM_INODES];
    char data_bitmap[NUM_BLOCKS];
    struct inode inodes[NUM_INODES];          // inode table
    char data[NUM_BLOCKS][BLOCK_SIZE];        // data blocks
};

struct disk disk;      // the whole disk, kept in memory
int cwd = ROOT;        // inode number of the current directory

/* ---------------- Inodes and blocks ---------------- */

// Find a free inode using the inode bitmap. Returns its number or -1.
int alloc_inode(int type) {
    for (int i = 0; i < NUM_INODES; i++) {
        if (disk.inode_bitmap[i] == 0) {
            disk.inode_bitmap[i] = 1;
            disk.inodes[i].type = type;
            disk.inodes[i].size = 0;
            disk.inodes[i].links = 1;
            for (int b = 0; b < NUM_DIRECT; b++)
                disk.inodes[i].blocks[b] = -1;
            return i;
        }
    }
    return -1;
}

// Find a free data block using the data bitmap. Returns its number or -1.
int alloc_block() {
    for (int i = 0; i < NUM_BLOCKS; i++) {
        if (disk.data_bitmap[i] == 0) {
            disk.data_bitmap[i] = 1;
            memset(disk.data[i], 0, BLOCK_SIZE);
            return i;
        }
    }
    return -1;
}

// Free all data blocks of an inode.
void free_blocks(int inum) {
    for (int b = 0; b < NUM_DIRECT; b++) {
        int blk = disk.inodes[inum].blocks[b];
        if (blk != -1) {
            disk.data_bitmap[blk] = 0;
            disk.inodes[inum].blocks[b] = -1;
        }
    }
    disk.inodes[inum].size = 0;
}

// Free an inode and its data blocks.
void free_inode(int inum) {
    free_blocks(inum);
    disk.inodes[inum].type = FREE;
    disk.inode_bitmap[inum] = 0;
}

int count_free_blocks() {
    int count = 0;
    for (int i = 0; i < NUM_BLOCKS; i++)
        if (disk.data_bitmap[i] == 0)
            count++;
    return count;
}

/* ---------------- Directories ---------------- */

// Get the list of entries stored in a directory's data block.
struct dir_entry *get_entries(int dir) {
    int blk = disk.inodes[dir].blocks[0];
    return (struct dir_entry *) disk.data[blk];
}

// Look up a name in a directory. Returns its inode number or -1.
int dir_lookup(int dir, const char *name) {
    struct dir_entry *entries = get_entries(dir);
    for (int i = 0; i < ENTRIES_PER_DIR; i++)
        if (entries[i].inum != -1 && strcmp(entries[i].name, name) == 0)
            return entries[i].inum;
    return -1;
}

// Add a (name, inode number) pair to a directory. Returns 0 or -1.
int dir_add(int dir, const char *name, int inum) {
    struct dir_entry *entries = get_entries(dir);
    for (int i = 0; i < ENTRIES_PER_DIR; i++) {
        if (entries[i].inum == -1) {
            entries[i].inum = inum;
            strcpy(entries[i].name, name);
            disk.inodes[dir].size += sizeof(struct dir_entry);
            return 0;
        }
    }
    printf("Error: Directory Full\n");
    return -1;
}

// Remove a name from a directory.
void dir_remove(int dir, const char *name) {
    struct dir_entry *entries = get_entries(dir);
    for (int i = 0; i < ENTRIES_PER_DIR; i++) {
        if (entries[i].inum != -1 && strcmp(entries[i].name, name) == 0) {
            entries[i].inum = -1;
            entries[i].name[0] = '\0';
            disk.inodes[dir].size -= sizeof(struct dir_entry);
            return;
        }
    }
}

// A directory is empty if it only has "." and "..".
int dir_is_empty(int dir) {
    struct dir_entry *entries = get_entries(dir);
    for (int i = 0; i < ENTRIES_PER_DIR; i++) {
        if (entries[i].inum != -1 &&
            strcmp(entries[i].name, ".") != 0 &&
            strcmp(entries[i].name, "..") != 0)
            return 0;
    }
    return 1;
}

// Make a new directory inode with "." and "..". Returns inode number or -1.
int make_directory(int parent) {
    int inum = alloc_inode(DIR_TYPE);
    if (inum == -1) {
        printf("Error: Disk Full (no free inodes)\n");
        return -1;
    }
    int blk = alloc_block();
    if (blk == -1) {
        printf("Error: Disk Full\n");
        free_inode(inum);
        return -1;
    }
    disk.inodes[inum].blocks[0] = blk;

    struct dir_entry *entries = get_entries(inum);
    for (int i = 0; i < ENTRIES_PER_DIR; i++)
        entries[i].inum = -1;              // all slots start empty

    dir_add(inum, ".", inum);              // "."  = itself
    dir_add(inum, "..", parent);           // ".." = its parent
    disk.inodes[inum].links = 2;
    return inum;
}

/* ---------------- Paths ---------------- */

// Follow a path one name at a time, like the "Access Paths" slide.
// Starts at "/" if the path begins with '/', otherwise at cwd.
int resolve_path(const char *path) {
    char copy[MAX_LINE];
    strcpy(copy, path);

    int cur = cwd;
    if (path[0] == '/')
        cur = ROOT;

    char *part = strtok(copy, "/");
    while (part != NULL) {
        if (disk.inodes[cur].type != DIR_TYPE)
            return -1;                     // can't go inside a file
        cur = dir_lookup(cur, part);       // "." and ".." work here too
        if (cur == -1)
            return -1;
        part = strtok(NULL, "/");
    }
    return cur;
}

// Find the name a directory uses for one of its children.
const char *find_name(int dir, int inum) {
    struct dir_entry *entries = get_entries(dir);
    for (int i = 0; i < ENTRIES_PER_DIR; i++)
        if (entries[i].inum == inum && strcmp(entries[i].name, ".") != 0 &&
            strcmp(entries[i].name, "..") != 0)
            return entries[i].name;
    return "?";
}

// Build the full path of a directory, like "/OS Project".
// Go up with "..", then ask the parent what our name is.
void build_path(int dir, char *out) {
    if (dir == ROOT) {
        out[0] = '\0';
        return;
    }
    int parent = dir_lookup(dir, "..");
    build_path(parent, out);
    strcat(out, "/");
    strcat(out, find_name(parent, dir));
}

// A name can't be empty, too long, have '/', or be "." or "..".
int valid_name(const char *name) {
    if (strlen(name) == 0 || strlen(name) >= MAX_NAME)
        return 0;
    if (strchr(name, '/') != NULL)
        return 0;
    if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0)
        return 0;
    return 1;
}

/* ---------------- File data ---------------- */

// Replace a file's data. Check for space FIRST so a failed write
// does not destroy the old data.
int write_data(int inum, const char *text, int len) {
    if (len > MAX_FILE_SIZE) {
        printf("Error: File Too Large (max %d bytes)\n", MAX_FILE_SIZE);
        return -1;
    }

    int needed = (len + BLOCK_SIZE - 1) / BLOCK_SIZE;   // round up
    int owned = 0;
    for (int b = 0; b < NUM_DIRECT; b++)
        if (disk.inodes[inum].blocks[b] != -1)
            owned++;
    if (needed > count_free_blocks() + owned) {
        printf("Error: Disk Full\n");
        return -1;
    }

    free_blocks(inum);
    int offset = 0;
    for (int b = 0; b < needed; b++) {
        int blk = alloc_block();
        disk.inodes[inum].blocks[b] = blk;

        int chunk = len - offset;
        if (chunk > BLOCK_SIZE)
            chunk = BLOCK_SIZE;
        memcpy(disk.data[blk], text + offset, chunk);
        offset += chunk;
    }
    disk.inodes[inum].size = len;
    return 0;
}

// Copy a file's data into buf. Returns the number of bytes.
int read_data(int inum, char *buf) {
    int size = disk.inodes[inum].size;
    int offset = 0;
    for (int b = 0; offset < size; b++) {
        int chunk = size - offset;
        if (chunk > BLOCK_SIZE)
            chunk = BLOCK_SIZE;
        memcpy(buf + offset, disk.data[disk.inodes[inum].blocks[b]], chunk);
        offset += chunk;
    }
    return size;
}

/* ---------------- Saving and loading the disk ---------------- */

// Like mkfs: make an empty file system with only "/".
void format_disk() {
    memset(&disk, 0, sizeof(disk));
    disk.sb.magic = MAGIC;
    disk.sb.num_inodes = NUM_INODES;
    disk.sb.num_blocks = NUM_BLOCKS;
    disk.sb.block_size = BLOCK_SIZE;
    make_directory(ROOT);                  // root is inode 0, its parent is itself
}

// Save the disk ATOMICALLY (Persistence Part 2 slide):
// write a temp file, fsync it, then rename it over the real file.
void save_disk() {
    int fd = open(TEMP_FILE, O_CREAT | O_WRONLY | O_TRUNC, 0644);
    if (fd == -1) {
        perror("Error opening file");
        return;
    }
    ssize_t bytes_written = write(fd, &disk, sizeof(disk));
    if (bytes_written == -1) {
        perror("Error writing to file");
        close(fd);
        return;
    }
    fsync(fd);                             // force the data onto the disk
    close(fd);
    rename(TEMP_FILE, DISK_FILE);          // swap in the new disk
}

// Like mounting: read the disk and check the superblock first.
void load_disk() {
    int fd = open(DISK_FILE, O_RDONLY);
    if (fd == -1) {
        printf("[System] No disk found. Creating '%s'.\n", DISK_FILE);
        format_disk();
        save_disk();
        return;
    }
    ssize_t bytes_read = read(fd, &disk, sizeof(disk));
    close(fd);

    if (bytes_read != sizeof(disk) || disk.sb.magic != MAGIC) {
        printf("[System] Disk is invalid. Formatting a new one.\n");
        format_disk();
        save_disk();
    }
}

/* ---------------- Commands ---------------- */
// Commands that change the disk return 1 so main() saves it.

int cmd_mkdir(char *name) {
    if (!valid_name(name)) {
        printf("Error: invalid name '%s'\n", name);
        return 0;
    }
    if (dir_lookup(cwd, name) != -1) {
        printf("Error: '%s' already exists\n", name);
        return 0;
    }
    int inum = make_directory(cwd);
    if (inum == -1)
        return 0;
    if (dir_add(cwd, name, inum) == -1) {
        free_inode(inum);
        return 0;
    }
    return 1;
}

int cmd_touch(char *name) {
    if (!valid_name(name)) {
        printf("Error: invalid name '%s'\n", name);
        return 0;
    }
    int existing = dir_lookup(cwd, name);
    if (existing != -1) {
        if (disk.inodes[existing].type == DIR_TYPE)
            printf("Error: '%s' is a directory\n", name);
        return 0;                          // file already exists
    }
    int inum = alloc_inode(FILE_TYPE);
    if (inum == -1) {
        printf("Error: Disk Full (no free inodes)\n");
        return 0;
    }
    if (dir_add(cwd, name, inum) == -1) {
        free_inode(inum);
        return 0;
    }
    return 1;
}

void cmd_ls() {
    struct dir_entry *entries = get_entries(cwd);
    for (int i = 0; i < ENTRIES_PER_DIR; i++) {
        if (entries[i].inum == -1)
            continue;
        if (strcmp(entries[i].name, ".") == 0 || strcmp(entries[i].name, "..") == 0)
            continue;
        struct inode *node = &disk.inodes[entries[i].inum];
        if (node->type == DIR_TYPE)
            printf("\"%s\" <DIR>\n", entries[i].name);
        else
            printf("\"%s\" (%d bytes)\n", entries[i].name, node->size);
    }
}

void cmd_cd(char *path) {
    int inum = resolve_path(path);
    if (inum == -1)
        printf("Error: Directory Not Found: '%s'\n", path);
    else if (disk.inodes[inum].type != DIR_TYPE)
        printf("Error: '%s' is not a directory\n", path);
    else
        cwd = inum;
}

void cmd_pwd() {
    char path[MAX_LINE];
    build_path(cwd, path);
    if (cwd == ROOT)
        printf("/\n");
    else
        printf("%s\n", path);
}

// rm works like unlink(): remove the name, lower the link count,
// and free the inode when no names point to it anymore.
int cmd_rm(char *name) {
    int inum = dir_lookup(cwd, name);
    if (inum == -1) {
        printf("Error: File Not Found: '%s'\n", name);
        return 0;
    }
    if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0) {
        printf("Error: cannot remove '%s'\n", name);
        return 0;
    }
    if (disk.inodes[inum].type == DIR_TYPE && !dir_is_empty(inum)) {
        printf("Error: Directory Not Empty: '%s'\n", name);
        return 0;
    }

    dir_remove(cwd, name);
    disk.inodes[inum].links--;
    if (disk.inodes[inum].type == DIR_TYPE || disk.inodes[inum].links == 0)
        free_inode(inum);
    return 1;
}

int cmd_write(char *name, char *text) {
    int inum = dir_lookup(cwd, name);
    if (inum == -1) {
        printf("Error: File Not Found: '%s' (use touch first)\n", name);
        return 0;
    }
    if (disk.inodes[inum].type != FILE_TYPE) {
        printf("Error: '%s' is a directory\n", name);
        return 0;
    }
    if (write_data(inum, text, strlen(text)) == -1)
        return 0;
    return 1;
}

void cmd_read(char *name) {
    char buf[MAX_FILE_SIZE + 1];
    int inum = dir_lookup(cwd, name);
    if (inum == -1) {
        printf("Error: File Not Found: '%s'\n", name);
        return;
    }
    if (disk.inodes[inum].type != FILE_TYPE) {
        printf("Error: '%s' is a directory\n", name);
        return;
    }
    int len = read_data(inum, buf);
    buf[len] = '\0';
    printf("%s\n", buf);
}

// cp: make a NEW inode and copy the data into new blocks.
// dest can be a new name, or a directory to copy into.
int cmd_cp(char *src_name, char *dest) {
    char buf[MAX_FILE_SIZE];
    int src = dir_lookup(cwd, src_name);
    if (src == -1) {
        printf("Error: File Not Found: '%s'\n", src_name);
        return 0;
    }
    if (disk.inodes[src].type != FILE_TYPE) {
        printf("Error: cp only copies files\n");
        return 0;
    }

    int target_dir = cwd;
    char *new_name = dest;
    int d = resolve_path(dest);
    if (d != -1 && disk.inodes[d].type == DIR_TYPE) {
        target_dir = d;                    // copy into that directory
        new_name = src_name;               // keep the same name
    }
    if (!valid_name(new_name) || dir_lookup(target_dir, new_name) != -1) {
        printf("Error: '%s' already exists or is not a valid name\n", new_name);
        return 0;
    }

    int inum = alloc_inode(FILE_TYPE);
    if (inum == -1) {
        printf("Error: Disk Full (no free inodes)\n");
        return 0;
    }
    int len = read_data(src, buf);
    if (write_data(inum, buf, len) == -1 || dir_add(target_dir, new_name, inum) == -1) {
        free_inode(inum);                  // undo
        return 0;
    }
    return 1;
}

// mv works like rename(): only the directory entries change.
// The inode and its data blocks stay where they are.
int cmd_mv(char *src_name, char *dest) {
    int src = dir_lookup(cwd, src_name);
    if (src == -1) {
        printf("Error: File Not Found: '%s'\n", src_name);
        return 0;
    }
    if (strcmp(src_name, ".") == 0 || strcmp(src_name, "..") == 0) {
        printf("Error: cannot move '%s'\n", src_name);
        return 0;
    }

    int target_dir = cwd;
    char *new_name = dest;                 // rename in the same directory
    int d = resolve_path(dest);
    if (d != -1 && disk.inodes[d].type == DIR_TYPE) {
        target_dir = d;                    // move into that directory
        new_name = src_name;
    }

    // a directory can't be moved inside itself
    int check = target_dir;
    while (check != ROOT) {
        if (check == src) {
            printf("Error: cannot move a directory into itself\n");
            return 0;
        }
        check = dir_lookup(check, "..");
    }

    if (!valid_name(new_name) || dir_lookup(target_dir, new_name) != -1) {
        printf("Error: '%s' already exists or is not a valid name\n", new_name);
        return 0;
    }

    if (dir_add(target_dir, new_name, src) == -1)
        return 0;
    dir_remove(cwd, src_name);

    // a moved directory gets a new parent, so fix its ".."
    if (disk.inodes[src].type == DIR_TYPE) {
        struct dir_entry *entries = get_entries(src);
        for (int i = 0; i < ENTRIES_PER_DIR; i++)
            if (strcmp(entries[i].name, "..") == 0)
                entries[i].inum = target_dir;
    }
    return 1;
}

// stat: show inode info, like check_file_info() in Lab 11.
void cmd_stat(char *name) {
    int inum = dir_lookup(cwd, name);
    if (inum == -1) {
        printf("Error: File Not Found: '%s'\n", name);
        return;
    }
    struct inode *node = &disk.inodes[inum];
    printf("File: %s | Inode: %d | Links: %d | Size: %d bytes | Blocks:",
           name, inum, node->links, node->size);
    for (int b = 0; b < NUM_DIRECT; b++)
        if (node->blocks[b] != -1)
            printf(" %d", node->blocks[b]);
    printf("\n");
}

/* ---------------- Reading the command line ---------------- */

// Split a line into words. Text in "quotes" counts as one word,
// so names can have spaces:  mkdir "OS Project"
int parse(char *line, char *args[]) {
    int count = 0;
    int i = 0;
    while (line[i] != '\0' && count < MAX_ARGS) {
        while (line[i] == ' ')             // skip spaces
            i++;
        if (line[i] == '\0')
            break;

        if (line[i] == '"') {              // quoted word
            i++;
            args[count++] = &line[i];
            while (line[i] != '\0' && line[i] != '"')
                i++;
        } else {                           // normal word
            args[count++] = &line[i];
            while (line[i] != '\0' && line[i] != ' ')
                i++;
        }
        if (line[i] != '\0') {
            line[i] = '\0';                // end the word here
            i++;
        }
    }
    return count;
}

int main() {
    char line[MAX_LINE];
    char path[MAX_LINE];
    char *args[MAX_ARGS];

    load_disk();

    while (1) {
        build_path(cwd, path);
        printf("os_shell%s> ", path);
        fflush(stdout);

        if (fgets(line, MAX_LINE, stdin) == NULL)
            break;                         // end of input: save and quit
        if (strchr(line, '\n') == NULL && !feof(stdin)) {
            int ch;                        // line too long: skip the rest of it
            while ((ch = getchar()) != '\n' && ch != EOF)
                ;
            printf("Error: input line too long\n");
            continue;
        }
        line[strcspn(line, "\r\n")] = '\0';    // remove the newline

        int argc = parse(line, args);
        if (argc == 0)
            continue;

        int changed = 0;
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
        else if (strcmp(args[0], "stat") == 0 && argc == 2)
            cmd_stat(args[1]);
        else if (strcmp(args[0], "write") == 0 && argc == 3)
            changed = cmd_write(args[1], args[2]);
        else if (strcmp(args[0], "cp") == 0 && argc == 3)
            changed = cmd_cp(args[1], args[2]);
        else if (strcmp(args[0], "mv") == 0 && argc == 3)
            changed = cmd_mv(args[1], args[2]);
        else
            printf("Error: unknown command or wrong arguments (use \"quotes\" for spaces)\n");

        if (changed)
            save_disk();                   // save after every change
    }

    printf("Saving virtual file system ... ");
    save_disk();
    printf("Done.\n");
    return 0;
}