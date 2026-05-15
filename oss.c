//Rebecca Hanessian
//CS 4760
//Project 5: Resource Management
//oss file

#include "user_proc.h"

// Define options struct for command line arguments
typedef struct {
    int proc;
    int simul;
    float time;
    float inter;
    char logfile[50];
    int logmode;
} options_t;

struct circQueue {
	int processes[MAXPROC];
	int front;
	int back;
	int count;
};

// Create an array of state names used for printing table
const char* stateNames[] = {
    "EMPTY",
    "RUNNING",
    "BLOCKED",
    "TERMINATED"
};

// Create global variables
int totalWorkers = 0;
int launchNumber = 0;
int activeWorkers = 0;
int shmid = -1;
struct sharedMem *shm = NULL;
int printNano = 500000000;
int printSec = 0;
options_t options;
FILE *fptr = NULL;
int totalWorkersToLaunch = 0;
struct simClock nextLaunch;
int maxSimul = 0;
struct msgbufUser msgUser;
struct msgbufOSS msgOSS;
int msqid = -1;
struct circQueue blockQ;
int linesNum = 0;
const int MAXLINES = 10000;
char printMessage[100] = {0};
int logLimitAlert = 0;
int nanoInc = 10000000;
long long timeMaxNano = 0;
long long interNano = 0;
int nextRunIndex = 0;
int terminatedWorkers = 0;
int deadlockChecks = 0;
int deadlocksDetected = 0;
int deadlockRecoveries = 0;
long long totalWaitSec = 0;
long long totalWaitNano = 0;
int blockedWaits = 0;
int grantedRequests = 0;
int grantTableDue = 0;

// Function to limit logfile to 10000 lines
void logLimit(const char *output) {
	if (fptr == NULL) {
		return;
	}
	if (linesNum >= MAXLINES) {
		if (!logLimitAlert) {
			fprintf(stdout, "Maximum logfile output reached. Nothing more will be logged.\n");
			logLimitAlert = 1;
		}
		return;
	}

    int lines = 0;
    for (int i = 0; output[i]; i++) {
        if (output[i] == '\n') lines++;
    }
    if (output[strlen(output)-1] != '\n') lines++;

    if (linesNum + lines <= MAXLINES) {
        fprintf(fptr, "%s", output);
        fflush(fptr);
        linesNum += lines; 
    } else {
    	if (!logLimitAlert) {
    		fprintf(stdout, "Maximum logfile output reached. Nothing more will be logged.\n");
    		logLimitAlert = 1;
    	}
    	linesNum = MAXLINES;
    }
}

// Function to direct output to correct stream utilizing logfile limit
void writeOutput(FILE *stream, const char *message) {
    if (stream == fptr) {
        logLimit(message);
    } else {
        fprintf(stream, "%s", message);
    }
}

// Function to write verbose-only messages to the console and logfile
void writeVerboseLog(const char *message) {
	if (options.logmode == 2) {
		writeOutput(fptr, message);
		writeOutput(stdout, message);
	}
}

// Function to count granted requests and mark when verbose table is due
void recordGrantedRequest() {
	grantedRequests++;
	if (grantedRequests % 20 == 0) {
		grantTableDue = 1;
	}
}

// Function to print blocked queue
void printQueue(FILE *stream, const char *qName, int items[], int front, int count) {
    char message[500];
    
    snprintf(message, sizeof(message), "%s [ ", qName);
    writeOutput(stream, message);
    
    if (count == 0) {
    	writeOutput(stream, " ]\n");
    	return;
    }
    	
    int ind = front;
    for (int i = 0; i < count; i++) {
    	int tableIndex = items[ind];
    	
    	if (tableIndex >= 0 && tableIndex < MAXPROC) {
    		snprintf(message, sizeof(message), "PID %d", shm->table[tableIndex].pid);
    	} else {
    		snprintf(message, sizeof(message), "Empty");
    	}
    	writeOutput(stream, message);
        
        if (i < count - 1) {
            writeOutput(stream, " ");
        }
        ind = (ind + 1) % MAXPROC;
    }
    writeOutput(stream, " ]\n");
}

// Function to initialize queue
void initQueue(struct circQueue *q) {
	q->front = -1;
    q->back = -1;
    q->count = 0;
    for (int i = 0; i < MAXPROC; i++) {
        q->processes[i] = -1;
    }
}

// Check if queue is full or empty
int isEmpty(struct circQueue *q) {
    return q->count == 0;
}

// Function to add to queue
void enqueue(struct circQueue *q, int i) {
    if ((q->back + 1) % MAXPROC == q->front) {
        return;
    }
    if (q->front == -1) {
        q->front = 0;
        q->back = 0;
    } else {
        q->back = (q->back + 1) % MAXPROC;
    }
    q->processes[q->back] = i;
    q->count++;
}

// Function to get next process to run from queue
int dequeue(struct circQueue *q) {
    if (q->front == -1) return -1;
    int value = q->processes[q->front];
    q->processes[q->front] = -1;
    if (q->front == q->back) {
        q->front = -1;
        q->back = -1;
    } else {
        q->front = (q->front + 1) % MAXPROC;
    }
    q->count--;
    return value;
}

// Function to detect deadlocked processes
int detectDeadlock(int deadlocked[]) {
	int available[RES_CLASS];
	int finish[MAXPROC];
	int deadlockCount = 0;
	int changed = 1;

	for (int r = 0; r < RES_CLASS; r++) {
		available[r] = RES_INST;
	}

	for (int i = 0; i < MAXPROC; i++) {
		for (int r = 0; r < RES_CLASS; r++) {
			available[r] -= shm->table[i].resAllocated[r];
		}
	}

	for (int i = 0; i < MAXPROC; i++) {
		finish[i] = 1;
		if (shm->table[i].occupied && shm->table[i].active &&
			shm->table[i].state == BLOCKED && shm->table[i].resRequested > 0) {
			finish[i] = 0;
		}
	}

	while (changed) {
		changed = 0;
		for (int i = 0; i < MAXPROC; i++) {
			if (!finish[i]) {
				int requestedResource = shm->table[i].resRequested - 1;

				if (requestedResource >= 0 && requestedResource < RES_CLASS &&
					available[requestedResource] > 0) {
					for (int r = 0; r < RES_CLASS; r++) {
						available[r] += shm->table[i].resAllocated[r];
					}
					finish[i] = 1;
					changed = 1;
				}
			}
		}
	}

	for (int i = 0; i < MAXPROC; i++) {
		if (!finish[i]) {
			deadlocked[deadlockCount++] = i;
		}
	}

	return deadlockCount;
}

// Function to add two clock times together
struct simClock addClocks(struct simClock a, struct simClock b) {
	struct simClock result;
	result.seconds = a.seconds + b.seconds;
	result.nanoseconds = a.nanoseconds + b.nanoseconds;
	if (result.nanoseconds >= 1000000000) {
		result.seconds += result.nanoseconds / 1000000000;
		result.nanoseconds = result.nanoseconds % 1000000000;
	}
	return result;
}

// Function to add a blocked process's wait time to statistics
void addBlockedWaitTime(int ind) {
	long long sec = shm->ossClock.seconds - shm->table[ind].eventWaitSec;
	long long nano = shm->ossClock.nanoseconds - shm->table[ind].eventWaitNano;

	if (nano < 0) {
		sec--;
		nano += 1000000000LL;
	}

	if (sec < 0) {
		sec = 0;
		nano = 0;
	}

	totalWaitSec += sec;
	totalWaitNano += nano;
	if (totalWaitNano >= 1000000000LL) {
		totalWaitSec += totalWaitNano / 1000000000LL;
		totalWaitNano %= 1000000000LL;
	}
	blockedWaits++;
}

// Function to increment clock
void incClock() {
	shm->ossClock.nanoseconds += nanoInc;
	
	if (shm->ossClock.nanoseconds >= 1000000000) {
		(shm->ossClock.seconds)++;
		shm->ossClock.nanoseconds -= 1000000000;
	}
}

// Function to send message to a user process
void ossSendMsg(int i) {
	msgOSS.mtype = i + 1;
	if (msgsnd(msqid, &msgOSS, sizeof(msgOSS) - sizeof(long), 0) != 0) {
		fprintf(stderr, "OSS: msgsnd to user process %ld failed\n", msgOSS.mtype);
	}
}

// Function to count currently available instances of one resource class
int availableResource(int resIndex) {
	int allocated = 0;

	for (int i = 0; i < MAXPROC; i++) {
		allocated += shm->table[i].resAllocated[resIndex];
	}

	return RES_INST - allocated;
}

// Function to release all resources held by a process
void releaseAllResources(int ind) {
	for (int r = 0; r < RES_CLASS; r++) {
		shm->table[ind].resAllocated[r] = 0;
	}
}

// Function to clear a PCB slot
void clearPCBslot(int i) {
	shm->table[i].occupied = false;
	shm->table[i].launched = 0;
	shm->table[i].pid = 0;
    shm->table[i].startS = 0;
    shm->table[i].startN = 0;
    shm->table[i].eventWaitSec = 0;
    shm->table[i].eventWaitNano = 0;
    shm->table[i].resRequested = 0;
    shm->table[i].state = EMPTY;
    shm->table[i].active = false;
    for (int j = 0; j < RES_CLASS; j++) {
    	shm->table[i].resAllocated[j] = 0;
    }
}

// Function to check blocked q
void checkBlockQ() {
	int processesToCheck = blockQ.count;
	char message[200];

	for (int i = 0; i < processesToCheck; i++) {
		int ind = dequeue(&blockQ);

		if (ind < 0 || ind >= MAXPROC) {
			continue;
		}

		if (!shm->table[ind].occupied || !shm->table[ind].active ||
			shm->table[ind].state != BLOCKED) {
			continue;
		}

		int resClass = shm->table[ind].resRequested;
		int resIndex = resClass - 1;

		if (resIndex < 0 || resIndex >= RES_CLASS) {
			shm->table[ind].resRequested = 0;
			shm->table[ind].state = RUNNING;
			continue;
		}

		if (availableResource(resIndex) > 0) {
			shm->table[ind].resAllocated[resIndex]++;
			recordGrantedRequest();
			addBlockedWaitTime(ind);
			shm->table[ind].resRequested = 0;
			shm->table[ind].eventWaitSec = 0;
			shm->table[ind].eventWaitNano = 0;
			shm->table[ind].state = RUNNING;

			snprintf(message, sizeof(message),
				"OSS: Granting blocked PID %d request for resource %d at %lld:%lld\n",
				shm->table[ind].pid, resClass,
				shm->ossClock.seconds, shm->ossClock.nanoseconds);
			writeVerboseLog(message);
		} else {
			enqueue(&blockQ, ind);
		}
	}
}

// Function to handle response message from a user process
void handle(struct msgbufUser msg) {
	int ind = msg.pcbIndex;
	if (ind < 0 || ind >= MAXPROC) {
        fprintf(stderr, "OSS: Received invalid index %d\n", ind);
        return;
    }

    if (!shm->table[ind].occupied || !shm->table[ind].active) {
    	return;
    }

    int response = msg.action;
    char message[200];

    if (response == 0) {
    	pid_t childPid = shm->table[ind].pid;
    	releaseAllResources(ind);

    	shm->table[ind].resRequested = 0;
    	shm->table[ind].state = TERMINATED;
    	shm->table[ind].active = false;
    	activeWorkers--;
    	terminatedWorkers++;

    	snprintf(printMessage, sizeof(printMessage),
    		"OSS: Process PID %d terminated and released all resources at %lld:%lld\n",
    		childPid, shm->ossClock.seconds, shm->ossClock.nanoseconds);
    	writeOutput(stdout, printMessage);
    	writeOutput(fptr, printMessage);
    	waitpid(childPid, NULL, WNOHANG);
    	clearPCBslot(ind);
    	return;
    }

    int resClass = abs(response);
    int resIndex = resClass - 1;

    if (resIndex < 0 || resIndex >= RES_CLASS) {
    	fprintf(stderr, "OSS: Process PID %d sent invalid resource class %d\n",
    		shm->table[ind].pid, response);
    	return;
    }

    if (response < 0) {
    	if (shm->table[ind].resAllocated[resIndex] > 0) {
    		shm->table[ind].resAllocated[resIndex]--;
    		snprintf(message, sizeof(message),
    			"OSS: PID %d released resource %d at %lld:%lld\n",
    			shm->table[ind].pid, resClass,
    			shm->ossClock.seconds, shm->ossClock.nanoseconds);
    		writeVerboseLog(message);
    	}

    	shm->table[ind].resRequested = 0;
    	shm->table[ind].state = RUNNING;
    	return;
    }

    if (availableResource(resIndex) > 0) {
    	shm->table[ind].resAllocated[resIndex]++;
    	recordGrantedRequest();
    	snprintf(message, sizeof(message),
    		"OSS: Granting PID %d request for resource %d at %lld:%lld\n",
    		shm->table[ind].pid, resClass,
    		shm->ossClock.seconds, shm->ossClock.nanoseconds);
    	writeVerboseLog(message);
    	shm->table[ind].resRequested = 0;
    	shm->table[ind].state = RUNNING;
	    } else {
	    	shm->table[ind].resRequested = resClass;
	    	shm->table[ind].eventWaitSec = shm->ossClock.seconds;
	    	shm->table[ind].eventWaitNano = shm->ossClock.nanoseconds;
	    	shm->table[ind].state = BLOCKED;
	    	snprintf(message, sizeof(message),
	    		"OSS: PID %d request for resource %d not granted at %lld:%lld; process blocked\n",
	    		shm->table[ind].pid, resClass,
	    		shm->ossClock.seconds, shm->ossClock.nanoseconds);
	    	writeVerboseLog(message);
	    	enqueue(&blockQ, ind);
		    }
	}

// Function to get next unblocked process to run
int getNextRun() {
	for (int checked = 0; checked < MAXPROC; checked++) {
		int i = (nextRunIndex + checked) % MAXPROC;
		if (shm->table[i].occupied && shm->table[i].active &&
			shm->table[i].state == RUNNING) {
			nextRunIndex = (i + 1) % MAXPROC;
			return i;
		}
	}

	return -1;
}

// Function to terminate one deadlocked process and recover its resources
void recoverDeadlock(int deadlocked[], int count) {
	if (count <= 0) {
		return;
	}

	int ind = deadlocked[0];
	if (ind < 0 || ind >= MAXPROC || !shm->table[ind].active) {
		return;
	}

	pid_t childPid = shm->table[ind].pid;
	if (shm->table[ind].state == BLOCKED) {
		addBlockedWaitTime(ind);
	}
	releaseAllResources(ind);
	shm->table[ind].active = false;
	shm->table[ind].state = TERMINATED;
	activeWorkers--;
	terminatedWorkers++;
	deadlockRecoveries++;

	snprintf(printMessage, sizeof(printMessage),
		"OSS: Recovering deadlock by terminating PID %d at %lld:%lld\n",
		childPid, shm->ossClock.seconds, shm->ossClock.nanoseconds);
	writeOutput(stdout, printMessage);
	writeOutput(fptr, printMessage);

	if (childPid > 0) {
		kill(childPid, SIGTERM);
		waitpid(childPid, NULL, WNOHANG);
	}

	clearPCBslot(ind);
}

// Function to run one unblocked process and handle its message back to OSS
void runOneProcess() {
	int ind = getNextRun();

	if (ind == -1) {
		return;
	}

	ossSendMsg(ind);

	if (msgrcv(msqid, &msgUser, sizeof(msgUser) - sizeof(long), USER_TO_OSS, 0) == -1) {
		if (errno != EINTR) {
			perror("OSS: msgrcv from user process failed");
		}
		return;
	}

	handle(msgUser);
}

// Function to assign a total run time to a process
long long assignTime(long long maxNs) {
	if (maxNs <= 0) {
		return 0;
	}

	long long randomValue = ((long long)rand() * (RAND_MAX + 1LL)) + rand();
	return (randomValue % maxNs) + 1;
}

// Function to find empty slot in process table
int getEmpty() {
	for (int i = 0; i < MAXPROC; i++) {
		if (shm->table[i].occupied == false) {
			return i;
		} 
	}
	for (int j = 0; j < MAXPROC; j++) {
		if (shm->table[j].active == false) {
			clearPCBslot(j);
			return j;
		}
	}
	return -1;
}

// Function to get next launch time
struct simClock getNextLaunchTime() {
	struct simClock intervalClock = {0, interNano};
	return addClocks(shm->ossClock, intervalClock); 
}

// Function to check if enough time has passed to launch
int timeComplete(struct simClock a, struct simClock b) {
	if (a.seconds > b.seconds) return 1;
    if (a.seconds < b.seconds) return 0;
    return a.nanoseconds >= b.nanoseconds;	
}

// Function to fork and exec a user process
void forkUser(int i, long long secDuration, long long nanoDuration) {
	pid_t pid = fork();
	if (pid == 0) {
		char sec[256], nano[256], ind[10];
		snprintf(sec, sizeof(sec), "%lld", secDuration);
		snprintf(nano, sizeof(nano), "%lld", nanoDuration);
		snprintf(ind, sizeof(ind), "%d", i);
        char *newargv[] = {"./user_proc", sec, nano, ind, NULL};
        execvp(newargv[0],newargv);
        perror("Execvp error\n");
        exit(EXIT_FAILURE);
	} else if (pid > 0) {
		totalWorkers++;
		activeWorkers++;
		launchNumber = totalWorkers;
						
		shm->table[i].launched = totalWorkers;
		shm->table[i].occupied = true;
		shm->table[i].pid = pid;
		shm->table[i].active = true;
    	shm->table[i].startS = shm->ossClock.seconds;
    	shm->table[i].startN = shm->ossClock.nanoseconds;
    	shm->table[i].state = RUNNING;
	} else {
		perror("OSS: Fork error\n");
		exit(EXIT_FAILURE);
	}
} 

// Function to determine if oss should launch a new process
int chooseLaunch() {
	if (totalWorkers >= totalWorkersToLaunch) return 0;
	if (activeWorkers >= maxSimul) return 0;
	if (!timeComplete(shm->ossClock, nextLaunch)) return 0;
	return 1;
}

// Function to clean up at the end of program
void cleanup() {
	if (msqid != -1 && msgctl(msqid, IPC_RMID, NULL) == -1) {
		perror("OSS: msgctl to get rid of queue in parent failed\n");
	}
	if (fptr != NULL) {
		fclose(fptr);
	}
	for (int i = 0; shm != NULL && shm != (void *)-1 && i < MAXPROC; i++) {
		if (shm->table[i].occupied == 1 && shm->table[i].pid > 0) {
			kill(shm->table[i].pid, SIGTERM);
		}
	}
	while(wait(NULL) > 0);
	if (shm != NULL && shm != (void *) -1) {
		shmdt(shm);
	}
	if (shmid > 0) {
		shmctl(shmid, IPC_RMID, NULL);
	}
}

// Function to catch termination signals from ctrl-C and sigalrm
void cleanTerm (int signal) {
	if (signal == SIGALRM) {
		fprintf(stderr, "\n5 seconds passed. Terminating.\n");
	} else if (signal == SIGINT) {
		fprintf(stderr, "\nCtrl-C entered. Terminating.\n");
	} else if (signal == SIGSEGV) {
		fprintf(stderr, "\nSeg fault occurred. Terminating.\n");
	}
    exit(EXIT_FAILURE);
}

// Function to print -h usage message
void printUsage (const char* argmt){
	fprintf(stderr, "Usage: %s [-h] [-n proc] [-s simul] [-t timeLimitForChildren] [-i fractionOfSecondToLaunchChildren] [-f logfile] [-m logmode]\n", argmt);
	fprintf(stderr, "	proc is the number of user processes to launch\n");
	fprintf(stderr, "	simul is the number of processes that can run simultaneously\n");
	fprintf(stderr, "	timeLimitForChildren is the maximum simulated time that should pass before child process terminates (in seconds).\n");
	fprintf(stderr, "	fractionOdSecondToLaunchChildren is the minimum interval between launching child processes.\n");
	fprintf(stderr, "	logfile is the filename to write OSS output.\n");
	fprintf(stderr, "	logmode is either standard '1' or verbose '2'.\n");
	fprintf(stderr, "Default proc is 15, default simul is 7, default timeLimitForChildren is 5.7,\n default fractionOfSecondToLaunchChildren is 0.2, default logfile is 'logfile.txt', default logmode is 1.\n");
}

// Function to print start of OSS to console and logfile
void printOSSstart(pid_t osspid, FILE *stream, options_t options){
	char message[500];
	snprintf(message, sizeof(message),
		"OSS starting, PID: %d\n"
		"Called with:\n"
		"-n %d\n-s %d\n-t %f\n-i %f\n-f %s\n-m %d\n", 
		osspid, options.proc, options.simul, options.time, options.inter, options.logfile, options.logmode);
	writeOutput(stream, message);
}

// Function to format allocation vector
void formatAllocation(char *buf, size_t size, int allocation[]) {
	size_t taken = 0;
	int first = 1;
	int added;
	
	if (size == 0) {
		return;
	}

	added = snprintf(buf + taken, size - taken, "[");
	if (added < 0) {
		buf[0] = '\0';
		return;
	}
	if ((size_t)added >= size - taken) {
		buf[size - 1] = '\0';
		return;
	}
	taken += added;

	for (int r =0; r < RES_CLASS && taken < size; r++) {
		if (allocation[r] > 0) {
			added = snprintf(
				buf + taken, 
				size -taken, 
				"%s%d:%d",
				first ? "" : ", ",
				r + 1,
				allocation[r]
			);
			if (added < 0) return;
			if ((size_t)added >= size - taken) {
				taken = size - 1;
				break;
			}
			taken += added;
			first = 0;	
		}
	}
	if (taken < size) {
		snprintf(buf + taken, size - taken, "]");
	} else if (size > 0) {
		buf[size - 1] = '\0';
	}
		
}

// Function to print one PCB row, wrapping long allocation lists inside the allocation column
void printPCBRow(FILE *stream, int i, const char *allocationColumn) {
	const int allocationWidth = 28;
	char prefix[256];
	char blankPrefix[256];
	char segment[29];
	char line[500];
	size_t start = 0;
	int firstLine = 1;

	snprintf(prefix, sizeof(prefix),
		"%-6d %-10d %-9d %-7d %-9d %-10d %-13lld %-15d %-17lld ",
		i + 1,
		shm->table[i].occupied,
		shm->table[i].launched,
		shm->table[i].pid,
		shm->table[i].active,
		shm->table[i].startS,
		shm->table[i].startN,
		shm->table[i].eventWaitSec,
		shm->table[i].eventWaitNano);

	snprintf(blankPrefix, sizeof(blankPrefix),
		"%-6s %-10s %-9s %-7s %-9s %-10s %-13s %-15s %-17s ",
		"", "", "", "", "", "", "", "", "");

	while (allocationColumn[start] != '\0') {
		size_t remaining = strlen(allocationColumn + start);
		size_t take = remaining > (size_t)allocationWidth ? (size_t)allocationWidth : remaining;

		if (remaining > (size_t)allocationWidth) {
			size_t split = take;
			for (size_t j = take; j > 0; j--) {
				if (allocationColumn[start + j - 1] == ',') {
					split = j;
					break;
				}
			}
			take = split;
		}

		snprintf(segment, sizeof(segment), "%.*s", (int)take, allocationColumn + start);

		if (firstLine) {
			snprintf(line, sizeof(line), "%s%-28s %-7d %-9s\n",
				prefix,
				segment,
				shm->table[i].resRequested,
				stateNames[shm->table[i].state]);
			firstLine = 0;
		} else {
			snprintf(line, sizeof(line), "%s%-28s\n", blankPrefix, segment);
		}
		writeOutput(stream, line);

		start += take;
		if (allocationColumn[start] == ' ') {
			start++;
		}
	}
}

// Function to print process table to console and logfile
void printProcessTable(FILE *stream) {
	char message[500];
	char allocationColumn[128];
	
	snprintf(message, sizeof(message),
		"OSS PID:%d  SysClock Seconds: %lld SysClock Nanoseconds: %lld\n"
		"Process Table:\n"
		"%-6s %-10s %-9s %-7s %-9s %-10s %-13s %-15s %-17s %-28s %-7s %-9s\n", 
		getpid(), 
		shm->ossClock.seconds, 
		shm->ossClock.nanoseconds,
		"Entry:", 
		"Occupied:", 
		"Launch #:", 
		"PID:", 
		"Active:", 
		"Start Sec:", 
		"Start Nano:",  
		"Event Wait Sec:", 
		"Event Wait Nano:", 
		"Allocated:",
		"Request:",
		"State:"
	);
	writeOutput(stream, message);

    for (int i = 0; i < MAXPROC; i++) {
    	formatAllocation(allocationColumn, sizeof(allocationColumn), shm->table[i].resAllocated);
        printPCBRow(stream, i, allocationColumn);
    }
    writeOutput(stream, "----------------------------------------------------------------------------------------------------------------------------------------------------------------\n");
	printQueue(stream, "OSS: Blocked queue", blockQ.processes, blockQ.front, blockQ.count);
}

// Function to print available resources
void printResourceTable(FILE *stream) {
	char message[500];
	int used;

	writeOutput(stream, "Resource Table:\n");
	writeOutput(stream, "Class:      ");
	for (int r = 0; r < RES_CLASS; r++) {
		snprintf(message, sizeof(message), "R%-3d", r + 1);
		writeOutput(stream, message);
	}
	writeOutput(stream, "\nAvailable:  ");
	for (int r = 0; r < RES_CLASS; r++) {
		snprintf(message, sizeof(message), "%-4d", availableResource(r));
		writeOutput(stream, message);
	}
	writeOutput(stream, "\nAllocated:  ");
	for (int r = 0; r < RES_CLASS; r++) {
		used = RES_INST - availableResource(r);
		snprintf(message, sizeof(message), "%-4d", used);
		writeOutput(stream, message);
	}
	writeOutput(stream, "\n----------------------------------------------------------------------------------------------------------------------------------------------------------------\n");
}

// Function to print final report
void printFinalStats(FILE *stream) {
	char message[500];
	double avgWait = 0.0;

	if (blockedWaits > 0) {
		avgWait = ((double)totalWaitSec * 1000000000.0 + (double)totalWaitNano) / blockedWaits;
	}
	
	snprintf(message, sizeof(message),
		"\nFinal Report:\n"
		"Total processes launched: %d\n"
		"Total processes terminated: %d\n"
		"Deadlock detection runs: %d\n"
		"Deadlocks detected: %d\n"
		"Processes terminated for deadlock recovery: %d\n"
		"Blocked waits completed: %d\n"
		"Total blocked wait time: %lld:%09lld\n"
		"Average blocked wait time: %.2f ns\n",
		totalWorkers,
		terminatedWorkers,
		deadlockChecks,
		deadlocksDetected,
		deadlockRecoveries,
		blockedWaits,
		totalWaitSec,
		totalWaitNano,
		avgWait);
	writeOutput(stream, message);
}

// Main function
int main (int argc, char *argv[]){
// Cleanup upon termination
	atexit(cleanup);
	
// Signal variables
	signal(SIGINT, cleanTerm);
	signal(SIGALRM, cleanTerm);
	signal(SIGSEGV, cleanTerm);

// Default options if none are provided by user
    options.proc = 15;
    options.simul = 7;
    options.time = 5.7;
    options.inter = 0.2;
	options.logmode = 1;
	
	const char *fileName = "logfile.txt";
    strcpy(options.logfile, fileName);
	
	char opt;
	opterr = 0;
	
	// Getopt loop to get options values
	while ((opt = getopt (argc, argv, "hn:s:t:i:f:m:")) != -1)
		switch (opt) {
            case 'h':
                printUsage (argv[0]);
                return (EXIT_SUCCESS);
			case 'n':
				options.proc = atoi(optarg);
				break;
			case 's':
				options.simul = atoi(optarg);
				break;
			case 't':
				options.time = atof(optarg);
				break;
			case 'i':
				options.inter = atof(optarg);
				break;
			case 'f':
				strcpy(options.logfile, optarg);
				break;
			case 'm':
				options.logmode = atoi(optarg);
				break;
			default:
				printf ("Invalid option %c\n", opt);
				printUsage (argv[0]);
				return (EXIT_FAILURE);		
		}
    
// Get oss pid and set option variables
    pid_t osspid = getpid();
    totalWorkersToLaunch = options.proc;
    maxSimul = options.simul;
    if (options.logmode != 1 && options.logmode != 2) {
    	fprintf(stderr, "OSS: logmode must be 1 for standard logging or 2 for verbose logging.\n");
    	return EXIT_FAILURE;
    }
    
// Seed random number
	srand((unsigned int)time(NULL));

// Begin timer to max oss duration
	alarm(5);
	
// Opening logfile
	fptr = fopen(options.logfile, "w");
    if (fptr == NULL) {
        perror("Error opening logfile.\n");
        return EXIT_FAILURE;
    }
	
// Print oss starting to console and logfile
	printOSSstart(osspid, fptr, options);
	printOSSstart(osspid, stdout, options);
	
// Create shared memory
	key_t ossKey = ftok("oss.c", 'c');
	if (ossKey == -1) {
		perror("OSS: ftok for shared memory failed\n");
		exit(EXIT_FAILURE);
	}
	shmid = shmget(ossKey, sizeof(struct sharedMem), 0644 | IPC_CREAT | IPC_EXCL);
	if (shmid == -1 && errno == EEXIST) {
		int oldShmid = shmget(ossKey, sizeof(struct sharedMem), 0644);
		if (oldShmid != -1) {	
			shmctl(oldShmid, IPC_RMID, NULL);
		}
		shmid = shmget(ossKey, sizeof(struct sharedMem), 0644 | IPC_CREAT | IPC_EXCL);
	}
	if (shmid == -1) {
		perror("OSS: shmget failed\n");
		exit(EXIT_FAILURE);
	}
	shm = shmat(shmid, NULL, 0);
	if (shm == (void*) -1) {
		perror("OSS: shmat failed");
		shm = NULL;
		exit(EXIT_FAILURE);
	}
	memset(shm, 0, sizeof(struct sharedMem));
	
	fprintf(stdout, "OSS: Shared memory set up\n");
	logLimit("OSS: Shared memory set up\n");
		
// Create message queue
	FILE *queueFile = fopen("msgQueue.txt", "a");
	if (queueFile == NULL) {
		perror("OSS: failed to create msgQueue.txt");
		exit(EXIT_FAILURE);
	}
	fclose(queueFile);
	key_t msgkey;
	
	if ((msgkey = ftok("msgQueue.txt", 1)) == -1) {
		perror("OSS: ftok in OSS failed\n");
		exit(EXIT_FAILURE);
	}
	
	msqid = msgget(msgkey, PERMS | IPC_CREAT | IPC_EXCL); 
	if (msqid == -1 && errno == EEXIST) {
		int oldMsqid = msgget(msgkey, PERMS);
		if (oldMsqid != -1) {
			msgctl(oldMsqid, IPC_RMID, NULL);
		}
		msqid = msgget(msgkey, PERMS | IPC_CREAT | IPC_EXCL);
	}
	if (msqid == -1) {
		perror("OSS: msgget in OSS failed\n");
		exit(EXIT_FAILURE);
	}
	
	fprintf(stdout, "OSS: Message queue set up\n");
	logLimit("OSS: Message queue set up\n");
	
// Initialize occupied and pid columns in process table to 0
	for (int i = 0; i < MAXPROC; i++) {
    	shm->table[i].occupied = 0;
    	shm->table[i].pid = 0;
    	shm->table[i].active = 0;
    	shm->table[i].state = EMPTY;
	}
	
// Initialize system clock to 0s 0ns
	shm->ossClock.seconds = 0;
	shm->ossClock.nanoseconds = 0;
	
	timeMaxNano = options.time * 1000000000LL;
    interNano = (long long)(options.inter * 1e9);

// Initialize blocked queue
	initQueue(&blockQ);
	nextLaunch = shm->ossClock;
	
// Create simClocks to track when to print table/blocked q	
	struct simClock printTableClock = {0, 0};
	struct simClock printTableInc = {0, 500000000};
	struct simClock deadlockClock = {1, 0};
	struct simClock deadlockInc = {1, 0};
	int deadlocked[MAXPROC];

// Create loop to launch processes and send/receive messages
	while (totalWorkers < totalWorkersToLaunch || activeWorkers > 0) {
// Determine if a user process should be launched
		if (chooseLaunch()) {
			int emptySlot = getEmpty();
			if (emptySlot != -1) {
				long long burstTime = assignTime(timeMaxNano);
				long long secDuration = burstTime / 1000000000LL;
    			long long nanoDuration = burstTime % 1000000000LL;
				shm->table[emptySlot].occupied = true;
				forkUser(emptySlot, secDuration, nanoDuration);
				snprintf(printMessage, sizeof(printMessage), 
					"OSS: Generating process with PID %d at %lld:%lld\n", 
					shm->table[emptySlot].pid, shm->ossClock.seconds, shm->ossClock.nanoseconds);
				writeOutput(stdout, printMessage);
				writeOutput(fptr, printMessage);
				nextLaunch = getNextLaunchTime();
			}
		}
// Check if any blocked user processes should change to ready
		checkBlockQ();
// Select unblocked process, send a message, receive message back, handle message
		runOneProcess();
// In verbose mode, print allocation table every 20 granted requests
		if (options.logmode == 2 && grantTableDue) {
			snprintf(printMessage, sizeof(printMessage),
				"\nOSS: Verbose allocation snapshot after %d granted requests\n",
				grantedRequests);
			writeOutput(fptr, printMessage);
			writeOutput(stdout, printMessage);
			printProcessTable(fptr);
			printProcessTable(stdout);
			grantTableDue = 0;
		}
// Increment the clock
		incClock();
// Print process table every 0.5 s and list of blocked processes
		if (timeComplete(shm->ossClock, printTableClock)) {
			printProcessTable(stdout);
			printProcessTable(fptr);
			printResourceTable(stdout);
			printResourceTable(fptr);
			printTableClock = addClocks(printTableClock, printTableInc);
		}
// Every 0.5s print resource table and resources available
// Every 1 s check for deadlock, terminate a process in the deadlock
		if (timeComplete(shm->ossClock, deadlockClock)) {
			int deadlockCount = detectDeadlock(deadlocked);
			deadlockChecks++;
			if (deadlockCount > 0) {
				deadlocksDetected++;
				snprintf(printMessage, sizeof(printMessage),
					"OSS: Deadlock detected involving %d processes at %lld:%lld\n",
					deadlockCount, shm->ossClock.seconds, shm->ossClock.nanoseconds);
				writeOutput(stdout, printMessage);
				writeOutput(fptr, printMessage);
				recoverDeadlock(deadlocked, deadlockCount);
			}
			deadlockClock = addClocks(deadlockClock, deadlockInc);
		}
	}
// Output final statistics
	printFinalStats(stdout);
	printFinalStats(fptr);
}	
	
	

    
