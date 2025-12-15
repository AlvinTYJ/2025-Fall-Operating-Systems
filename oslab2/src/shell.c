#include <stdio.h>
#include <stdlib.h>
#include <stdbool.h>
#include <string.h>
#include <unistd.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <fcntl.h>
#include "../include/command.h"
#include "../include/builtin.h"

// ======================= requirement 2.3 =======================
/**
 * @brief 
 * Redirect command's stdin and stdout to the specified file descriptor
 * If you want to implement ( < , > ), use "in_file" and "out_file" included the cmd_node structure
 * If you want to implement ( | ), use "in" and "out" included the cmd_node structure.
 *
 * @param p cmd_node structure
 * 
 */
void redirection(struct cmd_node *p)
{
    int fd;

    if (p->in_file != NULL) {
        fd = open(p->in_file, O_RDONLY);
        if (fd < 0) {
            perror(p->in_file);
            exit(EXIT_FAILURE);
        }
        dup2(fd, STDIN_FILENO);
        close(fd);
    }

    if (p->out_file != NULL) {
        fd = open(p->out_file, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (fd < 0) {
            perror(p->out_file);
            exit(EXIT_FAILURE);
        }
        dup2(fd, STDOUT_FILENO);
        close(fd);
    }

    // ---------- PIPE INPUT (only if not default stdin) ----------
    if (p->in != 0) {            // 0 means "no pipe input"
        dup2(p->in, STDIN_FILENO);
        close(p->in);
    }

    // ---------- PIPE OUTPUT (only if not default stdout) ----------
    if (p->out != 1) {           // 1 means "no pipe output"
        dup2(p->out, STDOUT_FILENO);
        close(p->out);
    }
}
// ===============================================================

// ======================= requirement 2.2 =======================
/**
 * @brief 
 * Execute external command
 * The external command is mainly divided into the following two steps:
 * 1. Call "fork()" to create child process
 * 2. Call "execvp()" to execute the corresponding executable file
 * @param p cmd_node structure
 * @return int 
 * Return execution status
 */
int spawn_proc(struct cmd_node *p)
{
    pid_t pid;
    int status;

    pid = fork();
    if (pid < 0) {
        perror("fork");
        return 1;
    }

    if (pid == 0) {
        // Child process
        redirection(p);

        // execvp replaces the child process with the external program
        if (execvp(p->args[0], p->args) == -1) {
            perror(p->args[0]);
        }
        exit(EXIT_FAILURE);
    }
	else {
        //Parent process
		//printf("[parent] waiting for child %d\n", pid);
		//fflush(stdout);
        if (waitpid(pid, &status, 0) == -1) {
            perror("waitpid");
        }
    }
	
    return 1;
}
// ===============================================================

// ======================= requirement 2.4 =======================
/**
 * @brief 
 * Use "pipe()" to create a communication bridge between processes
 * Call "spawn_proc()" in order according to the number of cmd_node
 * @param cmd Command structure  
 * @return int
 * Return execution status 
 */
int fork_cmd_node(struct cmd *cmd)
{
    struct cmd_node *curr = cmd->head;
    int pipe_fd[2];
    int prev_read = 0;

    while (curr != NULL) {
        if (curr->next != NULL) {

            if (pipe(pipe_fd) == -1) {
                perror("pipe");
                return 1;
            }

            // Assign pipe ends to the current node
            curr->in  = prev_read;   // For first cmd, prev_read=0 (stdin)
            curr->out = pipe_fd[1];  // Write end of new pipe

            spawn_proc(curr);

            if (prev_read != 0) close(prev_read);// close previous read end
            close(pipe_fd[1]); // close write end in parent

            // Next command should read from the read end of this pipe
            prev_read = pipe_fd[0];
        }
        else {
            curr->in = prev_read;     // maybe a pipe, maybe stdin
            curr->out = 1;            // stdout unless redirection overrides

            spawn_proc(curr);

            if (prev_read != 0)
                close(prev_read);
        }
        curr = curr->next;
    }
    return 1;
}
// ===============================================================

void shell()
{
	while (1) {
		printf(">>> $ ");
		char *buffer = read_line();
		if (buffer == NULL)
			continue;

		struct cmd *cmd = split_line(buffer);
		
		int status = -1;
		// only a single command
		struct cmd_node *temp = cmd->head;
		
		if(temp->next == NULL){
			status = searchBuiltInCommand(temp);
			if (status != -1){
				int in = dup(STDIN_FILENO), out = dup(STDOUT_FILENO);
				if( in == -1 | out == -1)
					perror("dup");
				redirection(temp);
				status = execBuiltInCommand(status,temp);

				// recover shell stdin and stdout
				if (temp->in_file)  dup2(in, 0);
				if (temp->out_file){
					dup2(out, 1);
				}
				close(in);
				close(out);
			}
			else{
				//external command
				status = spawn_proc(cmd->head);
			}
		}
		// There are multiple commands ( | )
		else{
			
			status = fork_cmd_node(cmd);
		}
		// free space
		while (cmd->head) {
			
			struct cmd_node *temp = cmd->head;
      		cmd->head = cmd->head->next;
			free(temp->args);
   	    	free(temp);
   		}
		free(cmd);
		free(buffer);
		
		if (status == 0)
			break;
	}
}
