#include "receiver.h"
#include <errno.h>

static sem_t *g_sender_sem   = NULL;   // "/sender_sem"
static sem_t *g_receiver_sem = NULL;   // "/receiver_sem"
static int    g_shmid        = -1;     // for SHM cleanup

long long receive_ipc(message_t* message_ptr, mailbox_t* mailbox_ptr){
    struct timespec t0, t1;
    long long dt_ns = 0;

    if (mailbox_ptr->flag == MSG_PASSING){              // Message Passing (blocking)
        /* Wait for sender to announce a message is ready (not timed) */
        while (sem_wait(g_receiver_sem) == -1 && errno == EINTR) {}

        /* Time ONLY the kernel receive */
        ssize_t r;
        for (;;) {
            clock_gettime(CLOCK_MONOTONIC, &t0);
            r = msgrcv(mailbox_ptr->storage.msqid,
                    message_ptr,
                    sizeof(message_ptr->msgText),
                    0, 0);                           // blocking receive
            if (r >= 0) {
                clock_gettime(CLOCK_MONOTONIC, &t1);
                dt_ns = (t1.tv_sec - t0.tv_sec)*1000000000LL
                    + (t1.tv_nsec - t0.tv_nsec);
                break;
            }
            if (errno == EINTR) continue;              // retry if interrupted
            perror("msgrcv"); exit(1);
        }

        /* Let the sender send the next message */
        sem_post(g_sender_sem);

    } else { // SHARED_MEM
        message_t *slot = (message_t*)mailbox_ptr->storage.shm_addr;    // pointer to shared memory region

        // Wait outside the timed region
        while (sem_wait(g_receiver_sem) == -1 && errno == EINTR) {}     // wait until receiver semaphore unlocked

        // Only time the shared-memory load
        clock_gettime(CLOCK_MONOTONIC, &t0);                            // start timing
        *message_ptr = *slot;                                           // copy message from shared memory
        clock_gettime(CLOCK_MONOTONIC, &t1);                            // stop timing

        dt_ns = (t1.tv_sec - t0.tv_sec)*1000000000LL 
               + (t1.tv_nsec - t0.tv_nsec);                             // compute elapsed time (ns)
        sem_post(g_sender_sem);                                         // signal sender that memory is free again
    }
    return dt_ns;
}

int main(int argc, char* argv[]){
    /*  TODO: 
        1) Call receive(&message, &mailbox) according to the flow in slide 4
        2) Measure the total receiving time
        3) Get the mechanism from command line arguments
            • e.g. ./receiver 1
        4) Print information on the console according to the output format
        5) If the exit message is received, print the total receiving time and terminate the receiver.c
    */

    if (argc != 2){
        fprintf(stderr, "Usage: %s <1|2>\n", argv[0]);
        return 1;
    }

    mailbox_t mailbox_ptr = (mailbox_t){0};                 // zero-initialize mailbox (all fields = 0)
    mailbox_ptr.flag = atoi(argv[1]);                       // read mechanism (1=MSG_PASSING, 2=SHARED_MEM) from CLI
    long long sum_recv_ns = 0;                              // total measured receive time (ns)

    if (mailbox_ptr.flag == MSG_PASSING){                   // --- Message Queue path ---
        printf("Message Passing\n");
        key_t k = ftok("/tmp", 'A');                        // generate key for message queue
        int qid = msgget(k, IPC_CREAT | 0666);              // create/get message queue (rw-rw-rw-)
        if (qid == -1){ perror("msgget"); return 1; }       // bail on error
        mailbox_ptr.storage.msqid = qid;                    // store queue id in mailbox

        for (int i = 0; i < 50; ++i) {                  // retry up to ~5s
            g_sender_sem   = sem_open("/sender_sem", 0);
            g_receiver_sem = sem_open("/receiver_sem", 0);
            if (g_sender_sem != SEM_FAILED && g_receiver_sem != SEM_FAILED) break;
            struct timespec ts = {0, 100000000};        // 100 ms
            nanosleep(&ts, NULL);
        }
        if (g_sender_sem == SEM_FAILED || g_receiver_sem == SEM_FAILED){
            perror("sem_open");
            return 1;
        }
        sem_post(g_sender_sem);

    } else if (mailbox_ptr.flag == SHARED_MEM){             // --- Shared Memory path ---
        printf("Shared Memory\n");
        key_t k = ftok("/tmp", 'B');                        // generate key for shared memory
        g_shmid = shmget(k, sizeof(message_t),              // create/get shared segment sized for one message
                        IPC_CREAT | 0666);
        if (g_shmid == -1){ perror("shmget"); return 1; }   // bail on error
        void* addr = shmat(g_shmid, NULL, 0);               // attach segment into this process
        if (addr == (void*)-1){ perror("shmat"); return 1; }// bail on error
        mailbox_ptr.storage.shm_addr = (char*)addr;         // remember mapped address

        // open existing named semaphores (sender should have created them)
        for (int i = 0; i < 50; ++i) {                      // retry up to ~5s (50×100ms)
            g_sender_sem   = sem_open("/sender_sem", 0);    // open without O_CREAT
            g_receiver_sem = sem_open("/receiver_sem", 0);
            if (g_sender_sem != SEM_FAILED &&              // if both opened, stop retrying
                g_receiver_sem != SEM_FAILED) break;
            struct timespec ts = {0, 100000000};            // sleep 100 ms (not measured)
            nanosleep(&ts, NULL);
        }
        if (g_sender_sem == SEM_FAILED ||                   // still not opened? give up
            g_receiver_sem == SEM_FAILED) {
            perror("sem_open");
            return 1;
        }

    } else {                                                // invalid flag
        fprintf(stderr, "Unknown mechanism flag\n");
        return 1;
    }

    for (;;) {                                              // receive loop
        message_t m;                                        // buffer for one incoming message
        long long dt = receive_ipc(&m, &mailbox_ptr);       // receive one message & get its time

        if (strcmp(m.msgText, "__EXIT__") == 0) {           // sentinel from sender means “done”
            printf("Sender exit!\n");
            // do NOT add dt for the sentinel
            break;
        }

        sum_recv_ns += dt;                                   // accumulate time for real messages
        printf("Receiving message: %s\n", m.msgText);        // print the message
    }

    printf("Total time taken in receiving msg: %.6f s\n",    // print total measured time (seconds)
        sum_recv_ns / 1e9);

    // --- Cleanup ---
    if (mailbox_ptr.flag == MSG_PASSING){
        msgctl(mailbox_ptr.storage.msqid, IPC_RMID, NULL);   // remove the message queue

        if (g_sender_sem)   { sem_close(g_sender_sem);   g_sender_sem = NULL; }
        if (g_receiver_sem) { sem_close(g_receiver_sem); g_receiver_sem = NULL; }
        sem_unlink("/sender_sem");
        sem_unlink("/receiver_sem");

    } else if (mailbox_ptr.flag == SHARED_MEM){
        if (g_sender_sem)   { sem_close(g_sender_sem);   g_sender_sem = NULL; }  // close sem handles
        if (g_receiver_sem) { sem_close(g_receiver_sem); g_receiver_sem = NULL; }

        sem_unlink("/sender_sem");                           // unlink names so they disappear after last close
        sem_unlink("/receiver_sem");

        shmdt(mailbox_ptr.storage.shm_addr);                 // detach shared memory mapping
        if (g_shmid != -1){
            shmctl(g_shmid, IPC_RMID, NULL);                 // mark segment for deletion
        }
    }

    return 0;
}
