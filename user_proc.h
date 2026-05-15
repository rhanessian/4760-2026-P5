//Rebecca Hanessian
//CS 4760
//Project 5
//header file

#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <stdbool.h>
#include <getopt.h>
#include <sys/types.h>
#include <sys/signal.h>
#include <sys/msg.h>
#include <sys/ipc.h>
#include <sys/shm.h>
#include <sys/wait.h>
#include <unistd.h>
#include <signal.h>
#include <errno.h>
#include <math.h>
#include <string.h>
#include <time.h>

#define MAXPROC 18
#define MAXTEXT 200
#define PERMS 0644
#define EMPTY 0
#define RUNNING 1
#define BLOCKED 2
#define TERMINATED 3
#define RES_CLASS 10
#define RES_INST 5
#define USER_TO_OSS 100

struct PCB{
	bool occupied;					// is the slot being used
	int launched;					// number launched (if 5th then 5)
	pid_t pid;  					// pid of child
	bool active;					// is child still running 
    int startS;						// time created seconds
    long long startN;				// time created nanoseconds
    int eventWaitSec;				// time process became blocked, seconds
    long long eventWaitNano;		// time process became blocked, nanoseconds
    int resAllocated[RES_CLASS];	// resources the process currently has
    int resRequested;				// resource process is currently requesting
    int state;						// what is state       
};

struct simClock{
	long long seconds;
	long long nanoseconds;
};

struct sharedMem{
	struct simClock ossClock;
	struct PCB table[MAXPROC];
};

struct msgbufUser {
    long mtype;
    int pcbIndex;
    int action;
};

struct msgbufOSS {
	long mtype;
};
