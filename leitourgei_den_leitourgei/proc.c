#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
//#include <unistd.h>

#include <sys/mman.h>
//#include <sys/stat.h>

//#include <sys/wait.h>

#include <pthread.h>

#include "common.h"

//ορίζουμε ομαδοποιημένα τα ορίσματα για το thread επειδή η pthread_create δέχεται συνάρτηση με μόνο
//ένα όρισμα για αυτό βάζουμε τα βαζουμε μαζί σε struct
struct ctx {
    struct buffer *out; /*buffer στον οποίο γραφουμε (προς enc)*/
    struct buffer *in; /*buffer στον οποίο διαβάζω (απο enc)*/
    int id; 
};

//η συνάρτηση void *receiver λαμβάνει και εμφανίζει ότι έρχεται από την ENC
void *receiver(void *arg){
    struct ctx *c = arg;   
    while(1) {
        sem_wait(&c->in->full);  /*κοιμάται μέχρι να έρθει το μήνυμα (χωρίς busy waiting)*/

        //ελέγχος αν γράφτηκε TERM έτσι ώστε να τερματίζει 
        if(c->in->msg.type == TERM) {
            sem_post(&c->in->empty);    /*ελευθέρωση buffer εισόδου*/
            printf("P%d: TERM received, terminating\n", c->id);
        
            //στέλνει TERM πίσω για να κλείσει και η αντίστροφη διαδρομή (ENC, CHAN, ENC της άλλης κατεύθυνσης) 
            sem_wait(&c->out->empty);
            c->out->msg.type = TERM;
            sem_post(&c->out->full);  /*ειδοποιεί την ENC*/
            
            exit(0); /*τερματισμός όλης της διεργασίας*/
        }
        if(c->in->msg.type == FAILED) /*αν το μήνυμα απέτυχε*/
            printf("Message not delivered: %s\n", c->in->msg.text);
        else 
            printf("P%d received: %s\n", c->id, c->in->msg.text);  /*αλλιώς το κανονικό μήνυμα (DATA)*/
        sem_post(&c->in->empty);
    }
    return NULL;   /*δεν θα φτάσει ποτέ εδώ υπάρχει για να είναι σωστή η συνάρτηση (επιστρέφει void *)*/
}




int main(int argc, char *argv[]){
    //έλεγχος ότι έχουμ ετην σωστή εντολή (έχει 2 λέξεις ./proc 1 ή ./proc 2)
    if(argc != 2){
        fprintf(stderr, "Usage: %s <1|2>\n", argv[0]);
        return 1;
    }

    //κείμενο γίνεται ακέραιος
    int id = atoi(argv[1]);
    //επιτρέπονται μόνο 1 και 2
    if(id != 1 && id != 2){
        fprintf(stderr, "Usage: %s <1|2>\n", argv[0]);
        return 1;
    }

    int fd = shm_open(SHM_NAME, O_RDWR, 0);
    if (fd == -1) {
        perror("shm_open fail");
        return 1;
    }

    //την χαρτογραφεί στην διεργασία και με το map_shared βλέπουμε τις αλλαγές των άλλων διεργασιών και αυτές τις δικές μας
    struct shared *sh = mmap(NULL, sizeof(struct shared), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (sh == MAP_FAILED) {
        perror("mmap fail");
        return 1;
    }

    //printf("I am P%d\n", id);
    //printf("proc reads: %s\n", sh->p1_to_enc1.msg.text);

 
    //ετοιμάζει τα ορίσματα του thread, ανάλογα με το ποια P είναι
    struct ctx c;
    c.id = id;
    if(id == 1){
        c.out = &sh->p1_to_enc1; /*η P1 γράφει προς την ENC1*/
        c.in = &sh->enc1_to_p1; /*η P1 διαβάζει προς την ENC1*/
    }
    else {
        c.out = &sh->p2_to_enc2;  /*η P2 γράφει προς την ENC2*/
        c.in = &sh->enc2_to_p2;   /*η P2 διαβάζει προς την ENC2*/
    }

    pthread_t t;
    pthread_create(&t, NULL, receiver, &c);  /*ξεκινά το thread λήψης */
    

    //κύριο thread κάνει την καταχώρηση μηνυμάτων 
    char line[MAX_TEXT + 1];   /*χώρος για μία γραμμή + '\0'*/
    
    //επαναλαμβάνεται μέχρι να πατηθεί Enter
    while (fgets(line, sizeof(line), stdin) != NULL){
        
        line[strcspn(line, "\n")] = '\0'; /*αφαιρεί το '\n' του τέλους*/

        sem_wait(&c.out->empty); 
        strcpy(c.out->msg.text, line);
        
        //ελέγχος αν γράφτηκε TERM έτσι ώστε να τερματίζει 
        if(strcmp(line, "TERM") == 0)
            c.out->msg.type = TERM;
        else
            c.out->msg.type = DATA;

        sem_post(&c.out->full);

        //μετά το TERM σταμτάει να διαβάζει απο το πληκτρολόγιο 
        if(c.out->msg.type == TERM) 
            break;
    }

    return 0; 
}



