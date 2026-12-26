/*
 * 
 *
 * Template file.
 * You will need to add more code here to execute the command table.
 *
 * NOTE: You are responsible for fixing any bugs this code may have!
 *
 */

#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <string.h>
#include <signal.h>
#include <fcntl.h>
#include <time.h>
#include <glob.h>
#include <wordexp.h>
#include <errno.h>
#include <vector>
#include <string>
#include <cctype>
#include <iostream>
#include <sstream>
#include "command.h"
#include "tokenizer.h"

// ignoring ctrl-c procedures :
// 1- the terminal recognizes the keypress, and the kernel generates SIGINT for the terminal's foreground process group.
// 2- the shell ignores it. The shell is in that foreground group and has set SIGINT to SIG_IGN,
//    so the signal is discarded and the shell stays alive.
// 3- the child handles it normally. It resets SIGINT to SIG_DFL before execvp, and since it is in the
//    foreground process group, it receives SIGINT; the default action terminates it.
// 4- after the child exits, the kernel sends SIGCHLD to the shell, which reaps the child and displays another prompt.
// handler : SIGCHLD is sent to the shell whenever a child terminates, and  sigchild_handler runs asynchronously. 
// It loops on waitpid(-1, WNOHANG) to reap every finished child, because signals don’t queue and one signal can stand for several deaths. 
// For each one it appends a line to the log using open, write and close, which are async-signal-safe, 
// since printf could deadlock if it interrupted code already inside stdio. 
// I save and restore errno so the code I interrupted still sees its own error value. The one shortcut is snprintf to format the pid.

// absolute path for the log file 
// cd changes the shell's working directory
// as sigchild handler will need an absolute log path file 
// to avoid writing in the wrong log path file
char log_path[1024] = "log"; 

// check next token by increasing index by 1
bool check_next_word(int &index, const std::vector<Token> &tokens) {
    ++index;
    if (index < 0 || index >= (int)tokens.size()) return false;
    return tokens[index].type == TOKEN_COMMAND || tokens[index].type == TOKEN_ARGUMENT;
}

void restart_shell()
{
    Command::_currentCommand.clear(); // reset the shell 
}

// removes the double quotes from a word
std::string strip_quotes(const std::string &w)
{
    std::string result;
    for (size_t i = 0; i < w.size(); i++)
    {
        if (w[i] != '"')
            result += w[i];
    }
    return result;
}

// checks if the command (or argument) typed by the user contains 
// any glob expansion characters (* or ?).
bool has_wildcard(const std::string &w)
{
    for (size_t i = 0; i < w.size(); i++)
    {
        if (w[i] == '*' || w[i] == '?')
            return true;
    }
    return false;
}

// adds one word to the current row, expanding wildcards when needed
// quoted words are never expanded, so "*" stays a literal *
void add_argument(const std::string &word, bool quoted)
{
    // only unquoted words that contain * or ? are expanded
    if (!quoted && has_wildcard(word))
    {
        // glob_t holds the list of file names that match the pattern
        glob_t g;
        memset(&g, 0, sizeof(g));   // zero it so glob starts from a clean state

        // glob returns 0 when at least one file matched
        if (glob(word.c_str(), 0, NULL, &g) == 0)
        {
            // each matching file becomes its own argument, like csh does
            // strdup is needed because clear() frees every argument later
            for (size_t k = 0; k < g.gl_pathc; k++)
                Command::_currentSimpleCommand->insertArgument(strdup(g.gl_pathv[k]));

            globfree(&g);   // release the memory glob allocated for the list
            return;         // the original pattern is not added, only its matches
        }

        globfree(&g);   // no match so keep the word as typed
    }

    // normal word, quoted word, or a pattern with no matches
    Command::_currentSimpleCommand->insertArgument(strdup(word.c_str()));
}

// appends one line to the log for a finished child
// called by sigchld_handler and by execute(), depending on who reaps the child
void log_child(pid_t pid)
{
    // format a message for the log.
    char buf[64];

    // snprintf() is not guaranteed to be async-signal-safe.
    int n = snprintf(buf, sizeof(buf), "Child process %d terminated\n", (int)pid);

    // open the log in append mode, creating it if it does not exist.
    // the mode 0644 is filtered by the process's umask.
    int fd = open(log_path, O_WRONLY | O_CREAT | O_APPEND, 0644);

    if (fd >= 0) {
        // Append the message to the log.
        // A robust implementation should check for errors and partial writes.
        write(fd, buf, n);

        // Release the file descriptor.
        close(fd);
    }
}

// runs automatically whenever a child terminates (sigchld)
// it reaps every finished child and writes one log line per child
// when a child dies, the kernel notifies its parent with SIGCHLD. 
// The handler calls waitpid() to reap the exited child, preventing a zombie.
void sigchld_handler(int sig) 
{
    // Preserve errno because this handler may interrupt code that uses it.
    int saved_errno = errno;

    int status;   // Receives the child's exit/status information from waitpid().
    pid_t pid;    // Receives the PID of each child that is reaped.

    // A single SIGCHLD can indicate that multiple children have exited.
    // Keep reaping until no more exited children are immediately available.
    while ((pid = waitpid(-1, &status, WNOHANG)) > 0) {

        log_child(pid);
    }

    // Restore errno so the interrupted code sees its original value.
    errno = saved_errno;
}

void parse(std::vector<Token> &tokens)
{
    // bug : using a local version of currentCommand and currentSimpleCommand instead of 
    // static versions before the main 

    // ->  Command currentCommand;
    // ->  SimpleCommand *currentSimpleCommand = new SimpleCommand();

    // initialize the command we are parsing
    Command::_currentSimpleCommand = NULL; // for each command seperately

    Command::_currentCommand._out_error = 0; // currentCommand represents the display table
    Command::_currentCommand._append = 0; 
    
    // an odd number of quotes in a word means that one was never closed
    for (size_t i = 0; i < tokens.size(); i++)
    {
        int quotes = 0;
        for (size_t j = 0; j < tokens[i].value.size(); j++)
        {
            if (tokens[i].value[j] == '"')
                quotes++;
        }
        if (quotes % 2 != 0)
        {
            std::cout << "Error : unclosed quote \n";
            restart_shell();
            return;
        }
    }

    // loop over each token
    int token_index = 0;
    
    while ( tokens[token_index].type != TOKEN_EOF )
    {
        TokenType token_t= tokens[token_index].type;
        std::string token_val = tokens[token_index].value;

        if ( token_t == TOKEN_COMMAND || token_t == TOKEN_ARGUMENT )
        {   // either TOKEN_COMMAND or TOKEN_ARGUMENT
            // make sure that the table already exists , if not initialize it by the
            // simple command we are making
            if (Command::_currentSimpleCommand == NULL)
            {
                Command::_currentSimpleCommand = new SimpleCommand();
                Command::_currentCommand.insertSimpleCommand(Command::_currentSimpleCommand);
            }
            
            // the tokenizer keeps the quotes, so a word containing one was quoted
            bool quoted = token_val.find('"') != std::string::npos;
            std::string word = strip_quotes(token_val);

            add_argument(word, quoted); 
        }

        else if (token_t == TOKEN_REDIRECT) // TOKEN_REDIRECT (>)
        {
           // check if next token is a word either a command or an arg
           // store it in _outFile
           // append flag off 
           
           if (check_next_word( token_index , tokens)) 
           {
                if (Command::_currentCommand._outFile != NULL)
                {
                    std::cout << "Error : redirected twice \n"; 
                    restart_shell();
                    return; // without execution
                }
                Command::_currentCommand._outFile = strdup(strip_quotes(tokens[token_index].value).c_str());     
                Command::_currentCommand._append = 0;
           }
           else
           {
                std::cout << "Error after (>) : insert word \n"; 
                restart_shell();
                return; // without execution
           }
           
        }

        else if ( token_t == TOKEN_PIPE ) // (|)
        {
            if (Command::_currentSimpleCommand == NULL)
            {
                std::cout << "Error in (|) : no previous command \n "; 
                restart_shell(); 
                return; // without execution
            }

            else // start new command
            {
                // pipe at the end is not caught
                // ex: ls |
                if (tokens[token_index+1].type != TOKEN_COMMAND && tokens[token_index+1].type != TOKEN_ARGUMENT)
                {
                    std::cout << "Error after (|) : insert word \n"; 
                    restart_shell();
                    return;
                }
                Command::_currentSimpleCommand = NULL;
            }
        }

        else if (token_t == TOKEN_APPEND) // TOKEN_APPEND (>>)
        {
           // Next token must be a Token command or a token argument 
           // to be a word
           // Store it in _outFile
           // append flag on 
           if (check_next_word( token_index , tokens)) 
           {
                if (Command::_currentCommand._outFile != NULL)
                {
                    std::cout << "Error : usage of (>>) twice \n"; 
                    restart_shell();
                    return; // without execution
                }
                Command::_currentCommand._outFile = strdup(strip_quotes(tokens[token_index].value).c_str());     
                Command::_currentCommand._append = 1;
           }
           else
           {
                std::cout << "Error after (>>) : insert word \n"; 
                restart_shell();
                return; // without execution
           }
           
        }

        else if (token_t == TOKEN_INPUT) // (<)
        {
            // check next token if word or not
            if (check_next_word( token_index , tokens)) 
            {
                if (Command::_currentCommand._inputFile != NULL)
                {
                    std::cout << "Error : duplicate usuage of (<) \n"; 
                    restart_shell();
                    return; // without execution
                }
                Command::_currentCommand._inputFile = strdup(strip_quotes(tokens[token_index].value).c_str());     
            } 
            else
            {
                std::cout << "Error after (<) : insert word \n"; 
                restart_shell();
                return; // without execution
            }
        }

        else if ( token_t == TOKEN_REDIRECT_AND_ERROR ) // (>>&)
        {
            // check next token if word
            if (check_next_word( token_index , tokens)) 
            {
                if (Command::_currentCommand._errFile != NULL)
                {
                    std::cout << "Error : duplicate usuage of (>>&) \n"; 
                    restart_shell();
                    return;
                }
                else
                {
                    Command::_currentCommand._errFile = strdup(strip_quotes(tokens[token_index].value).c_str());  
                    Command::_currentCommand._out_error = 1;
                }
            }
            else
            {
                std::cout << "Error after (>>&) : insert word \n"; 
                restart_shell();
                return; // without execution
            }

        }
        
        else if ( token_t == TOKEN_ERROR ) // (2>)
        {
            // check next token if word
            if (check_next_word( token_index , tokens)) 
            {
                if (Command::_currentCommand._errFile != NULL)
                {
                    std::cout << "Error : duplicate usuage of (2>) \n"; 
                    restart_shell();
                    return;
                }
                else
                {
                    Command::_currentCommand._errFile = strdup(strip_quotes(tokens[token_index].value).c_str());  
                }
            }
            else
            {
                std::cout << "Error after (2>) : insert word \n"; 
                restart_shell();
                return; // without execution
            }
        }

        else if ( token_t == TOKEN_BACKGROUND) // (&)
        {
            if ( tokens[token_index+1].type != TOKEN_EOF )
            {
                std::cout << "Error after (&) : not placed before EOF \n";
                restart_shell();
                return;
            }
            else
            {
                Command::_currentCommand._background = 1;
            }
        }
        
        token_index++;
    }

    // empty line and redirection-only lines
    if (Command::_currentCommand._numberOfSimpleCommands == 0) 
    {
        // if a redirection filename was set, but no command
        if (Command::_currentCommand._outFile != NULL || Command::_currentCommand._inputFile != NULL || Command::_currentCommand._errFile != NULL) 
        {
            std::cout << "Error: no command given \n";
        }
        restart_shell();
        return; 
    }

    Command::_currentCommand.execute();
}

SimpleCommand::SimpleCommand(){
    _numberOfAvailableArguments = 5;
    _numberOfArguments = 0;
    _arguments = (char **)malloc(_numberOfAvailableArguments * sizeof( char *));
}

void SimpleCommand::insertArgument(char *argument)
{
    if (_numberOfAvailableArguments == _numberOfArguments + 1)
    {
        _numberOfAvailableArguments *= 2;
        _arguments = (char **)realloc(_arguments,
                                      _numberOfAvailableArguments * sizeof(char *));
    }

    _arguments[_numberOfArguments] = argument;
    _arguments[_numberOfArguments + 1] = NULL;

    _numberOfArguments++;
}

Command::Command()
{
    _numberOfAvailableSimpleCommands = 1;
    // bug detected
    // malloc(_numberOfSimpleCommands * sizeof(SimpleCommand *));
    // we use _numberOfAvailableSimpleCommands (which is set to 1) instead of 
    // _numberOfSimpleCommands, because the latter is 0 and uninitialized at this point.
    _simpleCommands = (SimpleCommand **)
        malloc(_numberOfAvailableSimpleCommands * sizeof(SimpleCommand *));

    _numberOfSimpleCommands = 0;
    _outFile = 0;
    _inputFile = 0;
    _errFile = 0;
    _background = 0;
}

void Command::insertSimpleCommand(SimpleCommand *simpleCommand)
{
    if (_numberOfAvailableSimpleCommands == _numberOfSimpleCommands)
    {
        _numberOfAvailableSimpleCommands *= 2;
        _simpleCommands = (SimpleCommand **)realloc(_simpleCommands,
                                                    _numberOfAvailableSimpleCommands * sizeof(SimpleCommand *));
    }

    _simpleCommands[_numberOfSimpleCommands] = simpleCommand;
    _numberOfSimpleCommands++;
}

void Command::clear()
{
    for (int i = 0; i < _numberOfSimpleCommands; i++)
    {
        for (int j = 0; j < _simpleCommands[i]->_numberOfArguments; j++)
        {
            free(_simpleCommands[i]->_arguments[j]);
        }

        free(_simpleCommands[i]->_arguments);
        delete _simpleCommands[i]; // it was created with new
    }

    if (_outFile)
    {
        free(_outFile);
    }

    if (_inputFile)
    {
        free(_inputFile);
    }

    if (_errFile)
    {
        free(_errFile);
    }

    _numberOfSimpleCommands = 0;
    _outFile = 0;
    _inputFile = 0;
    _errFile = 0;
    _background = 0;
}

void Command::print()
{
    printf("\n\n");
    printf("              COMMAND TABLE                \n");
    printf("\n");
    printf("  #   Simple Commands\n");
    printf("  --- ----------------------------------------------------------\n");

    for (int i = 0; i < _numberOfSimpleCommands; i++)
    {
        printf("  %-3d ", i);
        for (int j = 0; j < _simpleCommands[i]->_numberOfArguments; j++)
        {
            printf("\"%s\" \t", _simpleCommands[i]->_arguments[j]);
        }
        printf("\n");
    }

    printf("\n\n");
    printf("  Output       Input        Error        Err&Out       Background\n");
    printf("  ------------ ------------ ------------ ------------ ------------\n");
    printf("  %-12s %-12s %-12s %-12s %-12s\n", _outFile ? _outFile : "default",
           _inputFile ? _inputFile : "default", _errFile ? _errFile : "default", _out_error == 1 ? _errFile : "default"
           ,_background ? "YES" : "NO");
    printf("\n\n");
}

void Command::execute()
{
    // code written from here
    // ----------------------------------------------------------------------------------------------------------------------------------
    
    //  core idea : The parent process duplicates itself to the child, 
    //  and the child process runs the command while the parent waits for it to finish.

    //  redirection :
    //  0 is Standard Input (keyboard).
    //  0 = Read from (Input)
    //  1 is Standard Output (terminal screen).
    //  1 = Write to (Output)
    //  2 is Standard Error (terminal screen)
    //  2 = Write to (Error)

    //  fork() : Return -1 for errors, 0 to the new process,
    //  and the process ID of the new process to the old process.

    // handle pipe before fork
    // int pipe(int fds[2])
    // fd[0] will be the fd(file descriptor) for the read end of pipe.
    // fd[1] will be the fd for the write end of pipe.
    // Returns : 0 on Success.

    if (_numberOfSimpleCommands == 1 ) {

        std::string name_cmd = _simpleCommands[0]->_arguments[0];

        if (name_cmd == "exit") 
        {
            std::cout << "Good bye!!\n";
            clear(); 
            exit(0);
        }

        if (name_cmd == "cd") 
        {
            const int argument_count = _simpleCommands[0]->_numberOfArguments;

            // use the dir stated in the argument "after cd" , else set the target directory to home directory
            const char* target_directory = (argument_count > 1) ? _simpleCommands[0]->_arguments[1] : std::getenv("HOME");

            if (target_directory == nullptr) 
            {
                std::fprintf(stderr, "cd: HOME is not set\n");
            } 

            else if (chdir(target_directory) != 0) 
            {
                std::perror("cd");
            }

            clear();
            return; // to avoid fork()
        }

    }

    int num_pipes = _numberOfSimpleCommands - 1;
    int (*pipes)[2] = nullptr;

    // error handling: pipes are only needed when there is more than one command
    if (num_pipes > 0)
    {
        pipes = static_cast<int (*)[2]>(
            std::malloc(static_cast<std::size_t>(num_pipes) * sizeof(*pipes))
        );

        if (pipes == nullptr) {
            std::perror("malloc");   // print to stderr
            clear();                 
            return;                  
        }
    }

    // 0 for success , -1 for failure , make sure all pipes successful
    for (int i = 0; i < num_pipes; i++) {

        if (pipe(pipes[i]) == -1) 
        {
            perror("pipe failed");
            
            // close previously opened pipes before exiting
            for (int z = 0; z < i; z++) 
            {
                close(pipes[z][0]);
                close(pipes[z][1]);
            }
            free(pipes); // free memory
            clear();     // clear before returning
            return;
        }
    }

    // store PIDs to wait for them specifically
    // remember each child’s process ID so you can wait for those exact children
    // the prompt may come back before your current pipeline has finished
    // or a finished child of the current line is never waited on and becomes a zombie
    std::vector<pid_t> pids; 

    // iterate over all rows in table
    for (int i = 0; i < _numberOfSimpleCommands; i++) 
    {
        pid_t pid = fork();

        // error 
        if (pid == -1) {
            perror("fork");
            break; 
        }

        // child process
        else if ( pid == 0)
        {
            // handling Pipes
            if (num_pipes > 0) 
            {
                // connect stdin to previous pipe
                // connect stdout to current pipe
                // close all pipe ends : needed to prevent not reaching
                // EOF which may cause indefinite loop (deadlock)

                if (i > 0) 
                {
                    dup2(pipes[i - 1][0], 0); // connect stdin to previous pipe , i > 0
                }

                //  last command in the pipeline shouldn't write to a pipe 
                //  it should write to the terminal (or a redirected file)
                if (i < num_pipes)
                {
                    dup2(pipes[i][1], 1);
                }

                for (int j = 0; j < num_pipes; j++) 
                {
                    close(pipes[j][0]); // close all read ends (fd[0])
                    close(pipes[j][1]); // close all write ends (fd([1]))
                }
                
            }

            // input redirection only applies to the FIRST command
            // grep element | cat < file.txt
            // grep element for input file
            // cat shows result of grep element for input file
            if (i == 0) 
            {
                // input redirection handling:
                if (_inputFile != NULL)
                {
                    int fd_input = open(_inputFile, O_RDONLY); // read-only mode

                    if ( fd_input < 0 ) 
                    {
                        perror("Error opening input file");
                        _exit(1); 
                    }

                    else 
                    {
                        dup2(fd_input, 0);
                    }

                    close(fd_input); 
                }
            }

            // Output and Error redirection only apply to the last command
            if (i == _numberOfSimpleCommands - 1) 
            {
                // output redirection handling ((> or >>))
                if (_outFile != NULL)
                {
                    int write_mode_flags = O_WRONLY | O_CREAT | (_append ? O_APPEND : O_TRUNC);
                    // O_WRONLY = write only mode
                    // O_TRUNC = if file exists , then rewrite from beginning in the file
                    // O_CREAT = if the error file inserted doesn't exist it creates it.
                    // ternary operator if _append = 1 then append to the output file
                    // else truncate

                    int fd_output = open(_outFile, write_mode_flags , 0644); 
                    // 0644 = file permission mode
                    // 0 : for c++ compiler to recognize it as an octal number
                    // 6 (owner permission) : 4 (read only) + 2 (write only) = 6 (read + write)
                    // 4 (group permission): 4 (read only)
                    // 4 (others permission) : 4 (read only)

                    if ( fd_output < 0 ) {
                        perror("Error opening output file");
                        _exit(1); 
                    }

                    dup2(fd_output, 1);

                    close(fd_output);
                }

                // error file redirection handling (2> or >>&)
                if (_errFile != NULL)
                {
                    int err_flags = O_WRONLY | O_CREAT | (_out_error == 1 ? O_APPEND : O_TRUNC);
                    // O_WRONLY = write only mode
                    // O_TRUNC = if file exists , then rewrite from beginning in the file
                    // O_CREAT = if the error file inserted doesn't exist it creates it.
                    // Use O_APPEND if _out_error is 1 (>>&), otherwise O_TRUNC
                    int fd_err = open(_errFile, err_flags, 0644); 

                    if ( fd_err < 0 ) {
                        perror("Error opening error file");
                        _exit(1); 
                    }
                    
                    dup2(fd_err, 2);

                    // if >>& was used, also redirect stdout (fd 1) to the error file
                    if (_out_error == 1) {
                        dup2(fd_err, 1);
                    }

                    close(fd_err);
                }
            }
            
            // restore default Ctrl-C behavior for child processes
            // because the child inherits the shell’s signal settings after fork().
            // The child resets SIGINT to SIG_DFL before exec(), so it terminates 
            // when it receives Ctrl-C from the foreground process group.
            signal(SIGINT, SIG_DFL);

            // i -> position of each row
            execvp( _simpleCommands[i]->_arguments[0],_simpleCommands[i]->_arguments );

            // perror to reach stderr
            perror(_simpleCommands[i]->_arguments[0]); 
            _exit(1); 
        }

        // parent process
        else
        {
            pids.push_back(pid); 

            // parent closes pipe ends so EOF is sent properly
            // the close in child is only for child not for parent 
            // so the parent need to close it's pipes properly to reach EOF
            if (num_pipes > 0) 
            {
                if (i > 0)
                {
                    close(pipes[i - 1][0]);
                }

                if (i < num_pipes)
                {
                    close(pipes[i][1]);
                } 

            }
        }
    }

    // wait for all the children after the loop finishes (prevents deadlock)
    if (_background == 0)
    {
        // wait for specific PIDs
        for (size_t i = 0; i < pids.size(); i++) 
        {
            // if the child is reaped here, the SIGCHLD handler will not find it, so log it here.
            // waitpid returns -1 if the handler reaped (and logged) the child first.
            if (waitpid(pids[i], NULL, 0) > 0)
                log_child(pids[i]);
        }
    }

    // free the memory-allocated pipes array
    if (num_pipes > 0) {
        free(pipes);
    }
    
    // code ends here
    // -----------------------------------------------------------------------------------------------------------------------------------
    clear();
}

void Command::prompt()
{
    while (true)
    {
        printf("myshell>");
        fflush(stdout);
        
        std::string input;
        if (!std::getline(std::cin, input)) 
        {
            // If user presses Ctrl+D (End of File), exit the shell cleanly
            if (std::cin.eof()) {
                printf("\n");
                break; 
            }
            // If user presses Ctrl+C, clear the error state and try again
            std::cin.clear(); 
            printf("\n"); 
            continue; 
        }
        
        std::vector<Token> tokens = tokenize(input);
        parse(tokens);
    }
}

Command Command::_currentCommand;
SimpleCommand *Command::_currentSimpleCommand;

int main()
{
    // build an absolute path for the log file, so cd can't move it
    char cwd[900];
    if (getcwd(cwd, sizeof(cwd)) != NULL) 
    {
        snprintf(log_path, sizeof(log_path), "%s/shell.log", cwd);
    }

    // ctrl-c targets the terminal's foreground process group, not just the shell.
    // if the shell receives SIGINT, it ignores it so the shell doesn't crash.

    // the shell itself ignores ctrl-c, children restore the default before execvp
    signal(SIGINT, SIG_IGN);

    // install the sigchld handler with sigaction
    // handle child deaths by running the sigchild_handler

    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));           // zero the struct so no garbage flags are set
    sa.sa_handler = sigchld_handler;      // function to run when a child terminates
    sigemptyset(&sa.sa_mask);             // do not block any extra signals inside the handler
    sa.sa_flags = SA_RESTART | SA_NOCLDSTOP;
    // sa_restart: interrupted calls like getline's read resume instead of failing
    // sa_nocldstop: only signal on termination, not when a child is merely stopped
    sigaction(SIGCHLD, &sa, NULL);

    // start the read loop: prompt, read a line, tokenize, parse, execute
    // it only returns on ctrl-d (end of input)
    Command::_currentCommand.prompt();
    return 0;
}