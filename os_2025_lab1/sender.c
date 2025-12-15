#include "sender.h"
#include <errno.h>

static sem_t *g_sender_sem = NULL;  // "/sender_sem"
static sem_t *g_receiver_sem = NULL; // "/receiver_sem"

long long send_ipc(message_t message, mailbox_t* mailbox_ptr){
    /*  TODO: 
        1. Use flag to determine the communication method
        2. According to the communication method, send the message
    */
    
    struct timespec t0, t1;
    long long dt_ns = 0;

    if (mailbox_ptr->flag == MSG_PASSING) {                     // using Message Passing
        /* Wait for permission to send (receiver must have posted this) */
        while (sem_wait(g_sender_sem) == -1 && errno == EINTR) {}

        /* Print message before sending — matches shared memory behavior */
        printf("Sending message: %s\n", message.msgText);
        fflush(stdout);

        /* Time only the actual kernel send */
        clock_gettime(CLOCK_MONOTONIC, &t0);
        if (msgsnd(mailbox_ptr->storage.msqid, &message,
                sizeof(message.msgText), 0) == -1) {         // blocking send
            perror("msgsnd");
            exit(1);
        }
        clock_gettime(CLOCK_MONOTONIC, &t1);

        dt_ns = (t1.tv_sec - t0.tv_sec) * 1000000000LL +
                (t1.tv_nsec - t0.tv_nsec);                     // compute ns time delta

        /* Notify receiver that a new message is available */
        sem_post(g_receiver_sem);
    } else { // SHARED_MEM
        message_t *slot = (message_t*)mailbox_ptr->storage.shm_addr; // pointer to shared memory slot

        // Block here until receiver has freed the slot.
        while (sem_wait(g_sender_sem) == -1 && errno == EINTR) {}

        // NOW print (so printing of the next line won't happen until receiver has consumed the previous one)
        printf("Sending message: %s\n", message.msgText);
        fflush(stdout);

        // Only time the shared-memory store
        clock_gettime(CLOCK_MONOTONIC, &t0);                      // start timing
        *slot = message;                                          // copy message into shared memory
        clock_gettime(CLOCK_MONOTONIC, &t1);                      // end timing

        dt_ns = (t1.tv_sec - t0.tv_sec)*1000000000LL 
               + (t1.tv_nsec - t0.tv_nsec);                       // compute time difference (ns)
        sem_post(g_receiver_sem);                                 // signal receiver that message is ready
    }
    return dt_ns;
}

int main(int argc, char* argv[]){
    /*  TODO: 
        1) Call send(message, &mailbox) according to the flow in slide 4
        2) Measure the total sending time
        3) Get the mechanism and the input file from command line arguments
            • e.g. ./sender 1 input.txt
                    (1 for Message Passing, 2 for Shared Memory)
        4) Get the messages to be sent from the input file
        5) Print information on the console according to the output format
        6) If the message form the input file is EOF, send an exit message to the receiver.c
        7) Print the total sending time and terminate the sender.c
    */
    
    if (argc != 3){
        fprintf(stderr, "Usage: %s <1|2> <input.txt>\n", argv[0]);
        return 1;
    }

    mailbox_t mailbox_ptr = {0};        // create an empty mailbox struct and set everything to 0
    mailbox_ptr.flag = atoi(argv[1]);   // read the first command-line argument (1 or 2) → store as communication method
    long long sum_send_ns = 0;          // variable to store total sending time (in nanoseconds)

    if (mailbox_ptr.flag == MSG_PASSING){      // if user chose Message Passing (flag = 1)
        printf("Message Passing\n");
        key_t k = ftok("/tmp", 'A');           // make a unique key for message queue
        int qid = msgget(k, IPC_CREAT | 0666); // create/get message queue with read-write permission
        if (qid == -1){ perror("msgget"); return 1; } // error check
        mailbox_ptr.storage.msqid = qid;       // save queue ID in mailbox

        g_sender_sem   = sem_open("/sender_sem",   O_CREAT, 0666, 1);  // allow first send
        g_receiver_sem = sem_open("/receiver_sem", O_CREAT, 0666, 0);  // receiver blocks initially
        if (g_sender_sem == SEM_FAILED || g_receiver_sem == SEM_FAILED){
            perror("sem_open");
            return 1;
        }

    } else if (mailbox_ptr.flag == SHARED_MEM){ // if user chose Shared Memory (flag = 2)
        printf("Shared Memory\n");
        key_t k = ftok("/tmp", 'B');            // make a different key for shared memory
        int shmid = shmget(k, sizeof(message_t), IPC_CREAT | 0666); // create/get shared memory
        if (shmid == -1){ perror("shmget"); return 1; }             // error check
        void* addr = shmat(shmid, NULL, 0);     // attach shared memory to sender’s address space
        if (addr == (void*)-1){ perror("shmat"); return 1; }        // error check
        mailbox_ptr.storage.shm_addr = (char*)addr; // save memory address in mailbox

        // create two named semaphores for synchronization between sender & receiver
        g_sender_sem  = sem_open("/sender_sem",  O_CREAT, 0666, 1); // sender starts unlocked (1)
        g_receiver_sem= sem_open("/receiver_sem", O_CREAT, 0666, 0); // receiver starts locked (0)
        if (g_sender_sem == SEM_FAILED || g_receiver_sem == SEM_FAILED){
            perror("sem_open");    // if creating semaphores failed
            return 1;
        }

    } else { // if invalid flag entered
        fprintf(stderr, "Unknown mechanism flag\n");
        return 1;
    }

    FILE* fp = fopen(argv[2], "r");
    if (!fp){ perror("fopen"); return 1; }

    char buf[1024];           // buffer to read one line (message) from the input file
    message_t m;              // message structure that will be sent
    m.mType = 1;              // set message type (required by System V message queue)

    while (fgets(buf, sizeof(buf), fp)){       // read each line from the input file until EOF
        size_t n = strcspn(buf, "\r\n");       // find newline character (\n or \r)
        buf[n] = '\0';                         // replace newline with string terminator

        // copy the line into message text safely (prevent overflow)
        strncpy(m.msgText, buf, sizeof(m.msgText) - 1);
        m.msgText[sizeof(m.msgText) - 1] = '\0';  // ensure message text is null-terminated

        sum_send_ns += send_ipc(m, &mailbox_ptr);     // actually send it & add sending time
    }

    // Send exit message
    strcpy(m.msgText, "__EXIT__");
    printf("End of input file! exit!\n");
    (void)send_ipc(m, &mailbox_ptr);

    printf("Total time taken in sending msg: %.6f s\n", sum_send_ns / 1e9);

    // CLEANUP: close the SAME handles you opened
    if (mailbox_ptr.flag == MSG_PASSING){
        if (g_sender_sem)   { sem_close(g_sender_sem);   g_sender_sem = NULL; }
        if (g_receiver_sem) { sem_close(g_receiver_sem); g_receiver_sem = NULL; }
    }
    else if (mailbox_ptr.flag == SHARED_MEM){
        if (g_sender_sem)  { sem_close(g_sender_sem);  g_sender_sem  = NULL; }
        if (g_receiver_sem){ sem_close(g_receiver_sem); g_receiver_sem= NULL; }
        shmdt(mailbox_ptr.storage.shm_addr);   // detach the shared memory segment from this process’s address space
    }
    
    fclose(fp);
    return 0;
}
