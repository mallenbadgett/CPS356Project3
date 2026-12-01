/*
 * CPS 356 - Operating Systems
 * Project 3 - File Directory 
 *
 * Authors: Camya Helton-Thomas, Jalen Anderson, Markala Allen-Badgett
 *
 */

#include <stdio.h>      
#include <string.h>     
#include <fcntl.h>      
#include <unistd.h>

#ifdef _WIN32
#include <io.h>
#endif

/* Disk file names  */
#define disk_file "vdisk.bin"    
#define temp_file "vdisk.tmp"    
#define magic_number 356


/*  Disk sizes */
#define block_size 512                                                  
#define num_inodes 64             
#define num_blocks 128            
#define num_direct 12             
#define max_file_size   (num_direct * block_size)   
#define max_name 28             
#define entries_per_dir 16             

/* node numbers and types */
#define root 0
#define free_type 0
#define file_type 1
#define directory_type  2

/* The shell limits */

//longer than the biggest file (6144) 
#define max_line 8192
#define max_arguments 4         

/*On the disk structures*/
struct superblock {
    int inode_count;
    int block_count;
    int block_bytes;
};

struct inode {
    int type;                
    int size;      
    //number of link that can point to the inode           
    int links;              
    //data will block numbers   
    int blocks[num_direct]; 
};

struct directory_entry {
    //if the directory had  empty slots the inode will be -1
    int inum;  
    //name will have a max of 28             
    char name[max_name];
};

    //directory entries are placed here: 
struct disk {
    struct superblock sb;
    struct inode inodes[num_inodes];         
    struct directory_entry dirs[num_inodes][entries_per_dir];  
    char inode_bitmap[num_inodes];
    char data_bitmap[num_blocks];
    char data[num_blocks][block_size];                
};

// the whole disk kept in the  memory
struct disk disk;     
int cwd = root;       
// Will find a free inode using the inode bitmap
int alloc_inode(int type) {
    for (int i = 0; i < num_inodes; i++) {
        if (disk.inode_bitmap[i] == 0)
        {
            disk.inode_bitmap[i] = 1;
            disk.inodes[i].type = type;
            disk.inodes[i].size = 0;
            disk.inodes[i].links = 1;

            for (int b = 0; b < num_direct; b++)
                disk.inodes[i].blocks[b] = -1;

            return i;
        }
    }
    return -1;
}

// Find a free data block using the data bitmap. Returns its number or -1.
int alloc_block() {
    for (int i = 0; i < num_blocks; i++) 
    {
        if (disk.data_bitmap[i] == 0) 
        {
            disk.data_bitmap[i] = 1;
            return i;
        }
    }
    return -1;
}

// Free all data blocks of an inode.
void free_blocks(int inum) 
{
    for (int b = 0; b < num_direct; b++) 
    {
        int blocks = disk.inodes[inum].blocks[b];
        if (blocks != -1) 
        {
            disk.data_bitmap[blocks] = 0;
            disk.inodes[inum].blocks[b] = -1;
        }
    }
    disk.inodes[inum].size = 0;
}

// Free an inode and its data blocks.
void free_inode(int inum) 
{
    free_blocks(inum);
    disk.inodes[inum].type = free_type;

    disk.inode_bitmap[inum] = 0;
}

int count_free_blocks() {
    int count = 0;
    for (int i = 0; i < num_blocks; i++)
        if (disk.data_bitmap[i] == 0)
            count++;
    return count;
}


// Can look up a name in a directory, will returns its inode number or -1.
int dir_lookup(int dir, char *name) 
{
    for (int i = 0; i < entries_per_dir; i++) {
        if (disk.dirs[dir][i].inum != -1 && strcmp(disk.dirs[dir][i].name, name) == 0)
            return disk.dirs[dir][i].inum;
    }
    return -1;
}

// Add a name and a inode number pair to the directory. 
//will returns either 0 or -1.
int dir_add(int dir, char *name, int inum)
 {
    for (int i = 0; i < entries_per_dir; i++)
     {
        if (disk.dirs[dir][i].inum == -1) 
        {
            disk.dirs[dir][i].inum = inum;
            strcpy(disk.dirs[dir][i].name, name);
            disk.inodes[dir].size += sizeof(struct directory_entry);
            return 0;
        }
    }
    printf("Error: Directory is full\n");
    return -1;
}

// remove a name from the directory
void dir_remove(int dir, char *name) 
{
    for (int i = 0; i < entries_per_dir; i++) 
    {
        if (disk.dirs[dir][i].inum != -1 && strcmp(disk.dirs[dir][i].name, name) == 0) {
            disk.dirs[dir][i].inum = -1;

            disk.dirs[dir][i].name[0] = '\0';
            disk.inodes[dir].size -= sizeof(struct directory_entry);
            return;
        }
    }
}




void dir_find(int dir, char *name) 
{
    for (int i = 0; i < entries_per_dir; i++) 
    {
        if (disk.dirs[dir][i].inum != -1 && strcmp(disk.dirs[dir][i].name, name) == 0) {
            disk.dirs[dir][i].inum = -1;

            disk.dirs[dir][i].name[0] = '\0';
            disk.inodes[dir].size -= sizeof(struct directory_entry);
            return;
        }
    }
}


// A directory is empty if it only has "." and ".."
int dir_is_empty(int dir) {
    for (int i = 0; i < entries_per_dir; i++)
     {
        if (disk.dirs[dir][i].inum != -1 &&
            strcmp(disk.dirs[dir][i].name, ".") != 0 &&
            strcmp(disk.dirs[dir][i].name, "..") != 0)
            return 0;
    }
    return 1;
}

// Will make a new directory inode with "." and ".." so empty
int make_directory(int parent)
 {
    int inum = alloc_inode(directory_type);
    if (inum == -1) {
        printf("Error: Disk Full\n");
        return -1;
    }
    for (int i = 0; i < entries_per_dir; i++)
        disk.dirs[inum][i].inum = -1;     

    dir_add(inum, ".", inum);      
    dir_add(inum, "..", parent);  

    disk.inodes[inum].links = 2;

    return inum;
}

int resolve_path(char *path) {
    int cur = cwd;
    int i = 0;

    if (path[0] == '/') {
        cur = root;
        i = 1;
    }

    while (path[i] != '\0') {
        char part[max_name];
        int len = 0;
        while (path[i] != '\0' && path[i] != '/') {
            if (len >= max_name - 1)
                return -1;            
            part[len] = path[i];
            len++;
            i++;
        }

        part[len] = '\0';
        if (path[i] == '/')
            i++;                         
        if (len == 0)
            continue;  
        if (disk.inodes[cur].type != directory_type)
            return -1;                     
        cur = dir_lookup(cur, part);      
        if (cur == -1)
            return -1;
    }
    return cur;
}

// Find the name a directory uses for one of its children.
char *find_name(int dir, int inum) 
{
    for (int i = 0; i < entries_per_dir; i++) 
    {
        if (disk.dirs[dir][i].inum == inum &&
            strcmp(disk.dirs[dir][i].name, ".") != 0 &&
            strcmp(disk.dirs[dir][i].name, "..") != 0)
            return disk.dirs[dir][i].name;
    }
    return "?";
}

void build_path(int dir, char *out) {
    int list[num_inodes];
    int count = 0;
    while (dir != root)
     {
        list[count] = dir;
        count++;
        dir = dir_lookup(dir, "..");
    }

    out[0] = '\0';
    for (int i = count - 1; i >= 0; i--) 
    {
        int parent = dir_lookup(list[i], "..");
        strcat(out, "/");
        strcat(out, find_name(parent, list[i]));
    }
}

// A name can't be empty
int valid_name(char *name)
 {
    if (strlen(name) == 0 || strlen(name) >= max_name)
        return 0;

    if (strchr(name, '/') != NULL)
        return 0;

    if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0)
        return 0;

    return 1;
}

int write_data(int inum, char *text, int len) 
    {
    if (len > max_file_size) {

        printf("Error: File Too Large (max %d bytes)\n", max_file_size);
        return -1;
    }

    int round_up = (len + block_size - 1) / block_size; 
      // round up
    int owned = 0;

    for (int b = 0; b < num_direct; b++)
        if (disk.inodes[inum].blocks[b] != -1)
            owned++;

    if (round_up > count_free_blocks() + owned)
     {
        printf("Error: Disk Full\n");
        return -1;
    }

    // get ne block but given back old ones
    free_blocks(inum);
    for (int b = 0; b < round_up; b++)
        disk.inodes[inum].blocks[b] = alloc_block();

    // copy the text by each character
    for (int i = 0; i < len; i++) 
    {
        int b = i / block_size;    
        int pos = i % block_size; 
        int blk = disk.inodes[inum].blocks[b];

        disk.data[blk][pos] = text[i];
    }

    disk.inodes[inum].size = len;
    return 0;
}

// Copy a file data into a buffer
int read_data(int inum, char *buffer)
 {
    int size = disk.inodes[inum].size;
    for (int i = 0; i < size; i++) 
    {
        int b = i / block_size;
        int pos = i % block_size;
        int blk = disk.inodes[inum].blocks[b];
        buffer[i] = disk.data[blk][pos];
    }
    return size;
}

// makes an empty file system with only "/".
void format_disk() 
{
    memset(&disk, 0, sizeof(disk));

    disk.sb.inode_count = num_inodes;
    disk.sb.block_count = num_blocks;
    disk.sb.block_bytes = block_size;

    make_directory(root);        
}

// write a temp file
// Save the disk atomically
void save_disk()
{
    // Write to a temporary file first
    int fd = open(temp_file, O_CREAT | O_WRONLY | O_TRUNC, 0644);

    if (fd == -1)
    {
        perror("Error opening file");
        return;
    }

    ssize_t bytes_written = write(fd, &disk, sizeof(disk));

    if (bytes_written == -1)
    {
        perror("Error writing to file");
        close(fd);
        return;
    }

#ifdef _WIN32
    _commit(fd);   // Windows
#else
    fsync(fd);    // Linux/macOS
#endif

    close(fd);
    rename(temp_file, disk_file);
}

// will read the disk and check the superblock first
void load_disk() 
{
    int fd = open(disk_file, O_RDONLY);
    if (fd == -1)
    {
        printf("[System] No disk found. Creating '%s'.\n", disk_file);
        format_disk();
        save_disk();
        return;
    }

    ssize_t bytes_read = read(fd, &disk, sizeof(disk));
    close(fd);

 if (bytes_read != sizeof(disk) ||
        disk.sb.inode_count != num_inodes || disk.sb.block_count != num_blocks ||
        disk.sb.block_bytes != block_size) 
        {

        printf("[System] Disk is invalid. Formatting a new one.\n");

        format_disk();
        save_disk();
    }
}


int cmd_mkdir(char *name) {
    if (!valid_name(name))
     {
        printf("Error: invalid name '%s'\n", name);
        return 0;
    }
    if (dir_lookup(cwd, name) != -1) 
    {
        printf("Error: '%s' already exists\n", name);
        return 0;
    }
    int inum = make_directory(cwd);

    if (inum == -1)
        return 0;
    if (dir_add(cwd, name, inum) == -1) 
    {
        free_inode(inum);
        return 0;
    }

    return 1;
}

int cmd_touch(char *name) {
    if (!valid_name(name))
     {
        printf("Error: invalid name '%s'\n", name);
        return 0;
    }

    //if file is
    int existing = dir_lookup(cwd, name);
    if (existing != -1)
     {
        if (disk.inodes[existing].type == directory_type)
            printf("Error: '%s' is a directory\n", name);
        return 0;                          
    }
    int inum = alloc_inode(file_type);
    if (inum == -1) {
        printf("Error: Disk Full (no free inodes)\n");
        return 0;
    }
    if (dir_add(cwd, name, inum) == -1) 
    {
        free_inode(inum);
        return 0;
    }
    return 1;
}

void cmd_ls() 
{
    for (int i = 0; i < entries_per_dir; i++)
     {
        int inum = disk.dirs[cwd][i].inum;
        char *name = disk.dirs[cwd][i].name;

        if (inum == -1)
            continue;
        if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0)
            continue;
        if (disk.inodes[inum].type == directory_type)
            printf("\"%s\" <DIR>\n", name);
        else
            printf("\"%s\" (%d bytes)\n", name, disk.inodes[inum].size);
    }
}

void cmd_cd(char *path) 
{
    int inum = resolve_path(path);

    if (inum == -1)
        printf("Error: Directory Not Found: '%s'\n", path);
    else if (disk.inodes[inum].type != directory_type)
        printf("Error: '%s' is not a directory\n", path);
    else
        cwd = inum;
}

void cmd_pwd()
 {
    char path[max_line];
    build_path(cwd, path);

    if (cwd == root)
        printf("/\n");
    else
        printf("%s\n", path);
}

int cmd_rm(char *name)
{
    int inum = dir_lookup(cwd, name);

    if (inum == -1) 
    {
        printf("Error: File Not Found: '%s'\n", name);
        return 0;
    }
    if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0)
    {
        printf("Error: cannot remove '%s'\n", name);
        return 0;
    }
    if (disk.inodes[inum].type == directory_type && !dir_is_empty(inum)) 

    {
        printf("Error: Directory Not Empty: '%s'\n", name);
        return 0;
    }

    dir_remove(cwd, name);
    free_inode(inum);

    return 1;
}

int cmd_write(char *name, char *text)
 {
    int inum = dir_lookup(cwd, name);

    if (inum == -1) {
        printf("Error: File Not Found: '%s' (use touch first)\n", name);
        return 0;
    }
    if (disk.inodes[inum].type != file_type) 
    {
        printf("Error: '%s' is a directory\n", name);
        return 0;
    }
    if (write_data(inum, text, strlen(text)) == -1)
        return 0;
    return 1;
}

void cmd_read(char *name) 
{
    char buffer[max_file_size + 1];
    int inum = dir_lookup(cwd, name);

    if (inum == -1) 
    {
        printf("Error: File Not Found: '%s'\n", name);
        return;
    }
    if (disk.inodes[inum].type != file_type) 
    {
        printf("Error: '%s' is a directory\n", name);
        return;
    }
    int len = read_data(inum, buffer);
    buffer[len] = '\0';
    printf("%s\n", buffer);
}

int cmd_cp(char *src_name, char *dest)
 {
    char buffer[max_file_size];
    int src = dir_lookup(cwd, src_name);

    if (src == -1) 
    {
        printf("Error: File Not Found: '%s'\n", src_name);
        return 0;
    }
    if (disk.inodes[src].type != file_type)
    {
        printf("Error: cp only copies files\n");
        return 0;
    }

    int target_dir = cwd;
    char *new_name = dest;
    int d = resolve_path(dest);

    if (d != -1 && disk.inodes[d].type == directory_type)
     {
        // copy into that directory
        target_dir = d;                    
        // keep the same name
        new_name = src_name;              
    }
    if (!valid_name(new_name) || dir_lookup(target_dir, new_name) != -1) 
    {
        printf("Error: '%s' already exists or is not a valid name\n", new_name);
        return 0;
    }

    int inum = alloc_inode(file_type);

    if (inum == -1) 
    {
        printf("Error: Disk Full\n");
        return 0;
    }
    int len = read_data(src, buffer);
    if (write_data(inum, buffer, len) == -1 || 
        dir_add(target_dir, new_name, inum) == -1) 
        
    {
        // undo
        free_inode(inum);                
        return 0;
    }
    return 1;
}


// The inode and its data blocks stay where they are.
int cmd_mv(char *src_name, char *dest)
 {
    int src = dir_lookup(cwd, src_name);

    if (src == -1) 
    {
        printf("Error: File Not Found: '%s'\n", src_name);
        return 0;
    }
    if (strcmp(src_name, ".") == 0 || strcmp(src_name, "..") == 0) 
    {
        printf("Error: cannot move '%s'\n", src_name);
        return 0;
    }

    int target_dir = cwd;
    // will rename in the same directory
    char *new_name = dest;                 
    int d = resolve_path(dest);
    if (d != -1 && disk.inodes[d].type == directory_type) {
         // will move into that directory
        target_dir = d;                    
        new_name = src_name;
    }

    // a directory can't be moved inside itself
    int check = target_dir;
    while (check != root)
     {
        if (check == src)
         {
            printf("Error: cannot move a directory into itself\n");
            return 0;
        }
        check = dir_lookup(check, "..");
    }

    if (!valid_name(new_name) || dir_lookup(target_dir, new_name) != -1) 
    {
        printf("Error: '%s' already exists or is not a valid name\n", new_name);
        return 0;
    }

    if (dir_add(target_dir, new_name, src) == -1)
        return 0;
    dir_remove(cwd, src_name);

    // a moved directory will be placed with a new parent
    if (disk.inodes[src].type == directory_type)
     {
        for (int i = 0; i < entries_per_dir; i++)
            if (strcmp(disk.dirs[src][i].name, "..") == 0)
                disk.dirs[src][i].inum = target_dir;
    }
    return 1;
}

// show inode info from Lab 11.
void cmd_stat(char *name)
 {
    int inum = dir_lookup(cwd, name);

    if (inum == -1) {
        printf("Error: File Not Found: '%s'\n", name);
        return;
    }
    printf("File: %s | Inode: %d | Links: %d | Size: %d bytes | Blocks:",
           name, inum, disk.inodes[inum].links, disk.inodes[inum].size);
    for (int b = 0; b < num_direct; b++)

        if (disk.inodes[inum].blocks[b] != -1)
            printf(" %d", disk.inodes[inum].blocks[b]);
    printf("\n");
}


int cmd_find(char *name)
{
    int inum = dir_lookup(cwd, name);

       if (inum == -1)
       {
           printf("Error: File Not Found: '%s'\n", name);
           return 0;
       }
    for (int i = 0; i < entries_per_dir; i++){
        if (disk.dirs[cwd][i].inum != -1 && strcmp(disk.dirs[cwd][i].name, name) == 0 )
        {
            printf("File found '%s'\n", name);
            return 0;
        }
    }
        printf("Error: directory Not Empty: '%s'\n", name);
        return 0;
}


int parse(char *line, char args[max_arguments][max_line])
 {
    int count = 0;
    int i = 0;

    while (line[i] != '\0' && count < max_arguments)
     {
        // skip any spaces
        while (line[i] == ' ')             
            i++;
        if (line[i] == '\0')
            break;

        int len = 0;

        // quoted word are coped until the next end quoute
        if (line[i] == '"') {             
            i++;
            while (line[i] != '\0' && line[i] != '"') {
                args[count][len] = line[i];
                len++;
                i++;
            }
            // skip the closing "
            if (line[i] == '"')
                i++;                       
        } else {                          
            while (line[i] != '\0' && line[i] != ' ') {
                args[count][len] = line[i];
                len++;
                i++;
            }
        }
        args[count][len] = '\0';
        count++;
    }
    return count;
}

int main() {
    char line[max_line];
    char path[max_line];
    char args[max_arguments][max_line];

    load_disk();

    while (1) {

        build_path(cwd, path);
        printf("os_shell%s> ", path);
        fflush(stdout);

         // end of input: save and quit
        if (fgets(line, max_line, stdin) == NULL)
            break;                        

        int n = strlen(line);              
        if (n > 0 && line[n - 1] == '\n')
            line[n - 1] = '\0';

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
        else if (strcmp(args[0], "find") == 0 && argc == 2)
            changed = cmd_find(args[1]);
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
        //Will save chnages after every save
            save_disk();                   
    }

    printf("Saving virtual file system ... ");
    save_disk();
    printf("Done.\n");
    return 0;
}