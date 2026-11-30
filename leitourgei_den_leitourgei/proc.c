#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>

#include <sys/mman.h>
#include <sys/stat.h>

#include <sys/wait.h>

#include <pthread.h>

#include "common.h"

//gia na perasoume dedomena sto thread 
struct ctx {
    struct buffer *out; /*buffer pou grafw (pros enc)*/
    struct buffer *in; /*buffer pou diabazw (apo enc)*/
    int id;
};

void *receiver(void *arg){
    struct ctx *c = arg;
    while(1) {
        sem_wait(&c->in->full);

        if(c->in->msg.type == TERM) {
            sem_post(&c->in->empty);
            printf("P%d: TERM received, terminating\n", c->id);
        
            //stelnei TERM pisw gia na kleisei h antistrofh diadromh 
            sem_wait(&c->out->empty);
            c->out->msg.type = TERM;
            sem_post(&c->out->full);
            
            exit(0);
        }
        if(c->in->msg.type == FAILED)
            printf("Message not delivered: %s\n", c->in->msg.text);
        else 
            printf("P%d received: %s\n", c->id, c->in->msg.text);
        sem_post(&c->in->empty);
    }
    return NULL;
}




int main(int argc, char *argv[]){
    if(argc != 2){
        fprintf(stderr, "Usage: %s <1|2>\n", argv[0]);
        return 1;
    }

    int id = atoi(argv[1]);
    if(id != 1 && id != 2){
        fprintf(stderr, "Usage: %s <1|2>\n", argv[0]);
        return 1;
    }

    int fd = shm_open(SHM_NAME, O_RDWR, 0);
    if (fd == -1) {
        perror("shm_open fail");
        return 1;
    }

    struct shared *sh = mmap(NULL, sizeof(struct shared), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (sh == MAP_FAILED) {
        perror("mmap fail");
        return 1;
    }

    //printf("I am P%d\n", id);
    //printf("proc reads: %s\n", sh->p1_to_enc1.msg.text);



   ///den ta prohgoumena if xreiazesai giati exeis thn receiver 

    struct ctx c;
    c.id = id;
    if(id == 1){
        c.out = &sh->p1_to_enc1;
        c.in = &sh->enc1_to_p1;
    }
    else {
        c.out = &sh->p2_to_enc2;
        c.in = &sh->enc2_to_p2;
    }

    pthread_t t;
    pthread_create(&t, NULL, receiver, &c);
    
    char line[MAX_TEXT + 1];
    while (fgets(line, sizeof(line), stdin) != NULL){
        line[strcspn(line, "\n")] = '\0';

        sem_wait(&c.out->empty);
        strcpy(c.out->msg.text, line);
        
        if(strcmp(line, "TERM") == 0)
            c.out->msg.type = TERM;
        else
            c.out->msg.type = DATA;

        sem_post(&c.out->full);
        if(c.out->msg.type == TERM) 
            break;
    }

    return 0;
}



