CPS 356 – Operating Systems Project 3 – Fall 2026

Team Members: Camya Helton-Thomas, Markala Allen-Badgett, Jalen Anderson

Instructor: Dr. Tam Nguyen

Programming Language: C Operating System: Linux / Ubuntu / macOS Compiler: GCC

PROJECT OVERVIEW
This project focuses on file systems and persistence in operating systems. The project contains one program written in C that simulates a command-line shell with its own virtual file system.

Shell Simulator with File System Persistence

The program simulates a shell that lets the user create, read, write, copy, move, and remove files and directories. All files and directories are stored inside a single binary file called vdisk.bin, which acts as a virtual disk. The virtual disk follows the file system design from the Persistence lectures and contains a superblock, an inode table, directory entries, an inode bitmap, a data bitmap, and data blocks. All changes are saved to vdisk.bin, so files and directories remain available the next time the program is launched.

SYSTEM REQUIREMENTS
The following tools are needed to compile and run the program:

Linux, Ubuntu, or macOS operating system
GCC compiler
Terminal

COMPILATION INSTRUCTIONS
Open the terminal and navigate to the folder containing os_shell.c.

Compile the program using the following command:

gcc os_shell.c -o os_shell

This command will compile the source code and create an executable named os_shell.

EXECUTION INSTRUCTIONS
Run the program using:

./os_shell

On the first run, the program creates a new virtual disk:

[System] No disk found. Creating 'vdisk.bin'.

The program then displays a prompt and waits for commands:

os_shell>

The prompt shows the current directory, for example:

os_shell/OS Project>

To start over with an empty file system, delete vdisk.bin before running the program.

SUPPORTED COMMANDS
mkdir [dirname]            Create a new directory.

touch [filename]           Create an empty file.

ls                         List the contents of the current directory.

cd [path]                  Change the current directory. Supports "/", "..", and full paths such as "/OS Project".

rm [name]                  Remove a file or an empty directory.

write [filename] "text"    Write text to a file. This replaces the file's old contents.

read [filename]            Display the contents of a file.

pwd                        Display the current absolute path.

cp [src] [dest]            Copy a file. dest can be a new file name or an existing directory.

mv [src] [dest]            Rename a file or directory, or move it into another directory.

stat [name]                Display inode information (inode number, links, size, and blocks).

exit                       Save the virtual file system and close the shell.

Names or text that contain spaces must be placed in double quotes, for example:

mkdir "OS Project"

EXPECTED OUTPUT
Example session:

os_shell> pwd
/
os_shell> mkdir "OS Project"
os_shell> cd "OS Project"
os_shell/OS Project> touch "Final Report.txt"
os_shell/OS Project> write "Final Report.txt" "Completed Project 3 for OS"
os_shell/OS Project> ls
"Final Report.txt" (26 bytes)
os_shell/OS Project> read "Final Report.txt"
Completed Project 3 for OS
os_shell/OS Project> exit
Saving virtual file system ... Done.

When the program is run again, the directory and file are still available:

os_shell> ls
"OS Project" <DIR>

ERROR HANDLING
The program displays an error message for the following cases:

File Not Found:

Displayed when a file or directory name does not exist in the current directory.

Directory Not Empty:

Displayed when trying to remove a directory that still contains files or directories.

Disk Full:

Displayed when there are no free inodes or not enough free data blocks to complete a write.

Additional errors include Directory Not Found, Directory is full, File Too Large, invalid names, names that already exist, and moving a directory into itself.

FILE SYSTEM DESIGN
The virtual disk uses the following structures:

Superblock:

Stores the number of inodes, the number of data blocks, and the block size. It is checked when the disk is loaded to make sure vdisk.bin is valid.

Inodes:

Each file and directory is an inode that stores its type, size, link count, and 12 direct pointers to data blocks.

Directory Entries:

Each directory is a list of (name, inode number) pairs. Every directory contains "." (itself) and ".." (its parent).

Bitmaps:

The inode bitmap and data bitmap track which inodes and data blocks are free (0) or in use (1).

Data Blocks:

File contents are stored in 512-byte data blocks.

Persistence:

The disk is loaded from vdisk.bin at startup and saved after every command that changes it and on exit. The save writes to a temporary file (vdisk.tmp), forces it to disk with fsync(), and then renames it to vdisk.bin so a crash cannot leave a half-written disk.

LIMITS
Maximum number of files and directories: 64

Maximum entries per directory: 16 (14 plus "." and "..")

Data blocks: 128 blocks of 512 bytes

Maximum file size: 6144 bytes (12 blocks)

Maximum name length: 27 characters

PROJECT FILE STRUCTURE
Project3/

Code/ FileDirSystem.c

Report/ CPS356_Project3_Report.pdf

Presentation/ Project3.pptx

README.txt

The "Code" folder contains the source code. The "Report" folder contains the technical report explaining the solution and results. The "Presentation" folder contains the project slides. The README.txt file provides instructions for compiling and running the program.

ADDITIONAL NOTES
The program was developed in C. The virtual disk file vdisk.bin is created automatically in the folder where the program is run. Commands such as rm, write, read, and stat work on names in the current directory, while cd accepts full paths. The program is intended to be compiled and run on Linux or macOS.