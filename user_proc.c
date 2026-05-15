// Rebecca Hanessian
// CS 4760
// Project 5: Resource Management
// user_proc file

#include "user_proc.h"

int shmid = -1;
int msqid = -1;
int pcbIndex = -1;
int rel_chance = 30;
long long durationSec = 0;
long long durationNano = 0;
struct sharedMem *shm = NULL;
struct simClock terminateTime;
struct msgbufOSS msgOSS;
struct msgbufUser msgUser;

void cleanup();
void cleanTerm(int sig);
int parseArgs(int argc, char *argv[]);
int attachSharedMemory();
int connectMessageQueue();
struct simClock addClocks(struct simClock a, struct simClock b);
void calculateTerminateTime();
int timeComplete(struct simClock a, struct simClock b);
int receiveOSSMessage();
int chooseAllocatedResource();
int chooseResourceRequest();
int chooseNextAction();
int userSendMessage(int action);

int main(int argc, char *argv[]) {
	int action = 0;
	int done = 0;

	atexit(cleanup);
	signal(SIGINT, cleanTerm);
	signal(SIGTERM, cleanTerm);
	signal(SIGALRM, cleanTerm);

	if (parseArgs(argc, argv) == -1) {
		return EXIT_FAILURE;
	}

	srand((unsigned int)(time(NULL) ^ getpid()));

	if (attachSharedMemory() == -1) {
		return EXIT_FAILURE;
	}

	if (connectMessageQueue() == -1) {
		return EXIT_FAILURE;
	}

	calculateTerminateTime();

	while (!done) {
		if (receiveOSSMessage() == -1) {
			return EXIT_FAILURE;
		}

		action = chooseNextAction();

		if (userSendMessage(action) == -1) {
			return EXIT_FAILURE;
		}

		if (action == 0) {
			done = 1;
		}
	}

	return EXIT_SUCCESS;
}

void cleanup() {
	if (shm != NULL && shm != (void *)-1) {
		shmdt(shm);
		shm = NULL;
	}
}

void cleanTerm(int sig) {
	(void)sig;
	exit(EXIT_FAILURE);
}

int parseArgs(int argc, char *argv[]) {
	char *endptr = NULL;
	long parsedIndex = 0;

	if (argc < 4) {
		fprintf(stderr, "user_proc: expected arguments: seconds nanoseconds pcbIndex\n");
		return -1;
	}

	errno = 0;
	durationSec = strtoll(argv[1], &endptr, 10);
	if (errno != 0 || *endptr != '\0' || durationSec < 0) {
		fprintf(stderr, "user_proc: invalid seconds value %s\n", argv[1]);
		return -1;
	}

	errno = 0;
	durationNano = strtoll(argv[2], &endptr, 10);
	if (errno != 0 || *endptr != '\0' || durationNano < 0 || durationNano >= 1000000000LL) {
		fprintf(stderr, "user_proc: invalid nanoseconds value %s\n", argv[2]);
		return -1;
	}

	errno = 0;
	parsedIndex = strtol(argv[3], &endptr, 10);
	if (errno != 0 || *endptr != '\0') {
		fprintf(stderr, "user_proc: invalid PCB index %s\n", argv[3]);
		return -1;
	}
	pcbIndex = (int)parsedIndex;

	if (pcbIndex < 0 || pcbIndex >= MAXPROC) {
		fprintf(stderr, "user_proc: invalid PCB index %d\n", pcbIndex);
		return -1;
	}

	return 0;
}

int attachSharedMemory() {
	key_t ossKey = ftok("oss.c", 'c');
	if (ossKey == -1) {
		perror("user_proc: ftok for shared memory failed");
		return -1;
	}

	shmid = shmget(ossKey, sizeof(struct sharedMem), PERMS);
	if (shmid == -1) {
		perror("user_proc: shmget failed");
		return -1;
	}

	shm = shmat(shmid, NULL, 0);
	if (shm == (void *)-1) {
		perror("user_proc: shmat failed");
		shm = NULL;
		return -1;
	}

	return 0;
}

int connectMessageQueue() {
	key_t msgkey = ftok("msgQueue.txt", 1);
	if (msgkey == -1) {
		perror("user_proc: ftok for message queue failed");
		return -1;
	}

	msqid = msgget(msgkey, PERMS);
	if (msqid == -1) {
		perror("user_proc: msgget failed");
		return -1;
	}

	return 0;
}

struct simClock addClocks(struct simClock a, struct simClock b) {
	struct simClock result;

	result.seconds = a.seconds + b.seconds;
	result.nanoseconds = a.nanoseconds + b.nanoseconds;

	if (result.nanoseconds >= 1000000000LL) {
		result.seconds += result.nanoseconds / 1000000000LL;
		result.nanoseconds %= 1000000000LL;
	}

	return result;
}

void calculateTerminateTime() {
	struct simClock duration;

	duration.seconds = durationSec;
	duration.nanoseconds = durationNano;
	terminateTime = addClocks(shm->ossClock, duration);
}

int timeComplete(struct simClock a, struct simClock b) {
	if (a.seconds > b.seconds) return 1;
	if (a.seconds < b.seconds) return 0;
	return a.nanoseconds >= b.nanoseconds;
}

int receiveOSSMessage() {
	long msgType = pcbIndex + 1;

	if (msgrcv(msqid, &msgOSS, sizeof(msgOSS) - sizeof(long), msgType, 0) == -1) {
		if (errno != EINTR) {
			perror("user_proc: msgrcv from oss failed");
		}
		return -1;
	}

	return 0;
}

int chooseAllocatedResource() {
	int held[RES_CLASS];
	int count = 0;

	for (int r = 0; r < RES_CLASS; r++) {
		if (shm->table[pcbIndex].resAllocated[r] > 0) {
			held[count++] = r + 1;
		}
	}

	if (count == 0) {
		return 0;
	}

	return held[rand() % count];
}

int chooseResourceRequest() {
	return (rand() % RES_CLASS) + 1;
}

int chooseNextAction() {
	int releaseClass;

	if (timeComplete(shm->ossClock, terminateTime)) {
		return 0;
	}

	releaseClass = chooseAllocatedResource();
	if (releaseClass > 0 && (rand() % 100) < rel_chance) {
		return -releaseClass;
	}

	return chooseResourceRequest();
}

int userSendMessage(int action) {
	msgUser.mtype = USER_TO_OSS;
	msgUser.pcbIndex = pcbIndex;
	msgUser.action = action;

	if (msgsnd(msqid, &msgUser, sizeof(msgUser) - sizeof(long), 0) == -1) {
		perror("user_proc: msgsnd to oss failed");
		return -1;
	}

	return 0;
}
