// shell.h — constants shared by every module of myshell.

#ifndef SHELL_H
#define SHELL_H

// Longest command line accepted 
#define MAX_LINE 4096

// Maximum number of argv entries per command 
#define MAX_ARGS 128

// Maximum number of commands in one pipeline 
#define MAX_CMDS 64

// Maximum number of redirections (<, >, >>, 2>, 2>>) attached to one command
#define MAX_REDIRS 16

// The prompt shown before every line is read
#define PROMPT "$ "

// prompt of the remote client, as shown in the Phase 4 screenshots
#define CLIENT_PROMPT ">>> "

// scheduler: quantum of a program's first turn and of every later turn (seconds)
#define QUANTUM_FIRST 3
#define QUANTUM_NEXT  7

// scheduler: assumed burst of a program that does not say how long it runs (seconds)
#define DEFAULT_BURST 5

// Exit codes used by a child process that failed to execute

#define EXIT_REDIRECT_FAILED 1   // could not open a redirection target 
#define EXIT_CANNOT_EXEC     126 // found the program but could not run it
#define EXIT_NOT_FOUND       127 // program does not exist in PATH  

#endif 
