#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// για την κοινόχρηστη μνήμη χρησιμοποιήθηκαν οι παρακάτω βιβλιοθήκες 
#include <fcntl.h> /*σημαίες o_creat, o_rdwr*/
#include <unistd.h> /*ftruncate, close, getpid*/
#include <sys/mman.h> /*shm_open, mmap, munmap, shm_unlink*/
#include <sys/stat.h> /*σταθερές δικαιωμάτων (mode)*/

#include <sys/wait.h> /*wait*/
#include <time.h> /*time (για το seed του srand)*/
#include <pthread.h> /*threads*/
#include <errno.h> /*errno (έλεγχος σφαλμάτων strtod/strtol)*/

#include "common.h" /*struct message, buffer, shared, ack_slot, enum*/

//Συνοπτικά η start.c δημιουργεί την κοινόχρηστη μνήμη και τους σημαφόρους και με fork τις διεργασίες ENC1, CHAN, ENC2. 
//Κάθε μία από αυτές τρέχει 2 threads (ένα ανά κατεύθυνση). Στο τέλος όταν τερματίσουν όλες αποδεσμεύει τα IPC

// η συνάρτηση unsigned int hash (djb2) παίρνει κείμενο και επιστρέφει αριθμό 32 bit (το checksum)
unsigned int hash(const char *s){
    //αρχική τιμή (seed) του djb2: 5381
    unsigned int h = 5381; 
    
    //όσο ο τρέχων χαρακτήρας δεν είναι '\0' (τέλος κειμένου) επανάλαβε
    while (*s){
        //πολλαπλασιάζει το μέχρι τώρα αποτέλεσμα επί 33, ώστε η θέση του χαρακτήρα να παίζει ρόλο και προσθέτει τον τρέχοντα χαρακτήρα
        //το unsignes char κάνει τους χαρακτήρες να είναι ενδιάμεσα σε 0-255 (δηλαδή όχι αρνητικούς) 
        h = h * 33 + (unsigned char)*s; 
        s++;
    }
    return h; 
}

//η συνάρτηση void corrupt αλλοιώνει κάθε χαρακτήρα με πιθανότητα p
void corrupt(char *s, double p){
    //για κάθε χαρακτήρα πάρνουμε τυχαίο αριθμό ενδιάμεσα από 0-1
    for(int i = 0; s[i] != '\0'; i++){
        double r = (double)rand() / RAND_MAX; 
        //με πιθανότητα p παίρνουμε ένα τυχαίο γράμμα ενδιάμεσα από a-z
        if(r<p) s[i] = 'a' + rand() % 26; 
    }
}

// η συνάρτηση void encode_loop ευθύνεται για την αποστολή 
//ENC που παίρνει μήνυμα από την P το στέλνει προς το κανάλι και περιμένει ACK/NACK
//οι μεταβλητές της συνάρτησης είναι:
//in: buffer από την P, out: buffer προς την CHAN, ack: θέση όπου ο δέκτης-thread αφήνει την απάντηση ACK/NACK,
//  n: μέγιστες αποστολές (μαζί με την πρώτη πρώτη), to_p: buffer προς την P (για να ειδοποιηθεί αν αποτύχει)
void encode_loop(struct buffer *in, struct buffer *out, struct ack_slot *ack, int n, struct buffer *to_p){
    while(1){
        sem_wait(&in->full); /*κοιμάται μέχρι να υπάρξει μήνυμα*/
        struct message m = in->msg; /*τοπικό αντίγραφο (για δπαναμετάδοση)*/
        sem_post(&in->empty); /*ελευθερώνει τον buffer της P*/

        //ελέγχος αν γράφτηκε TERM έτσι ώστε να τερματίζει   
        if(m.type == TERM){
            sem_wait(&out->empty); /*περιμένει ελεύθερη θέση προς chan*/
            out->msg = m; /*προωθεί το TERM (χωρίς checksum)*/
            sem_post(&out->full); /*ειδοποιεί ότι υπάρχει μήνυμα */
            return; /*thread τερματίζει*/
        }

        // αν το μήνυμα είναι κανονικό (όχι TERM)
        m.type = DATA; 
        sprintf(m.checksum, "%08x", hash(m.text)); 

        //επαναλαμβάνουμε μέχρι n αποστολές συνολικά 
        for(int attempt = 1; attempt <=n; attempt++){
            sem_wait(&out->empty); /*περιμένει ελεύθερο buffer*/
            out->msg = m; /*γράφει μήνυμα + checksum*/
            sem_post(&out->full);    /*ξυπνά την CHAN*/
            
            sem_wait(&ack->ready); /*κοιμάται μέχρι να ερθεί ACK/NACK (όχι buzy-waiting)*/
            if(ack->reply == ACK) /*βλέπουμε αν παραδώθηκε σωστά*/
                break;
            //NACK και τελευταία προσπάθεια     
            if(attempt == n){
                //printf("Message not delivered after %d attempts: %s\n", n, m.text);
                struct message f;
                memset(&f, 0, sizeof(f)); /*μηδενίζει όλα τα πεδία*/
                f.type = FAILED;    
                strcpy(f.text, m.text); /*δείχνει το μήνυμα που απέτυχε*/

                sem_wait(&to_p->empty); 
                to_p->msg = f;
                sem_post(&to_p->full);
            }
        }
    }
}

//η συνάρτηση void decode_loop ελέγχει το checksum προωθεί στην P και στέλνει ACK/NACK πίσω
//οι μεταβλητές της συνάρτησης είναι:
//in: buffer από την CHAN, to_p: buffer προς την P, reply_out: buffer προς την CHAN για ACK/NACK
//ack: θέση όπου αφηνόνται οι απαντήσεις για το δικό μας encode
void decode_loop(struct buffer *in, struct buffer *to_p, struct buffer *reply_out, struct ack_slot *ack){
    while(1){
        sem_wait(&in->full);
        struct message m = in->msg;
        sem_post(&in->empty);
        
        //ελέγχος αν γράφτηκε TERM έτσι ώστε να τερματίζει  
        if(m.type == TERM){
            sem_wait(&to_p->empty);
            to_p->msg =m;
            sem_post(&to_p->full);
            return;
        }

        if(m.type ==ACK || m.type == NACK){
            ack->reply = m.type;
            sem_post(&ack->ready);
            continue;
        }

        // εδώ το μήνυμα είναι DATA (ξαναυπολογίζεται το checksum)
        char cs[MAX_CHECKSUM +1];   /*8 hex + '\0*/
        sprintf(cs, "%08x", hash(m.text));

        struct message r; /*απάντηση*/
        memset(&r, 0, sizeof(r)); 

        //έλεγχος αν ταιριάζουν
        if(strcmp(cs, m.checksum) == 0){ 
            sem_wait(&to_p->empty);
            to_p->msg = m; /*παράδωση στην P*/
            sem_post(&to_p->full);
            r.type = ACK;  /*δεκτό μήνυμα*/
        }
        else {
            r.type = NACK; /*απόρριψη μηνύματος*/
            //printf("checksum mismatch, would send NACK\n");
        }

        sem_wait(&reply_out->empty); /*στέλνει ACK/NACK πίσω*/
        reply_out->msg = r;
        sem_post(&reply_out->full);
    }
}


//η συνάρτηση CHAN: προωθεί μηνύματα από τον in στον out αλλοιώνοντας μόνο τα DATA (τα ACK, NACK, TERM περνούν αναλλοίωτα)
void chan_loop(struct buffer *in, struct buffer *out, double p){
    srand(time(NULL) ^ getpid()); /*seed: διαφορετικό ανά εκτέλεση*/
    while(1){
        sem_wait(&in->full); /*περιμένει μήνυμα*/
        struct message m = in->msg;
        sem_post(&in->empty);

        //αλλοίωση μόνο των δεδομένων
        if(m.type == DATA){ 
            corrupt(m.text, p); /*αλλοίωση κειμένου*/
            corrupt(m.checksum, p); /*αλλοίωση και του checksum */
        }

        //συνεχίζουμε γράφοντας το πιθανώς αλλοιώμενο κείμενο
        sem_wait(&out->empty);
        out->msg = m;
        sem_post(&out->full);
        
        //όταν πάρουμε TERM το thread τερματίζει
        if(m.type == TERM)
            return;
    }
}


//η struct task είναι ορίσματα για ένα thread
//η pthread_create δέχεται συνάρτηση με μόνο ένα όρισμα για αυτό βάζουμε τα ορίσματα μαζί 
struct task{
    int kind; /*0 = encode, 1= decode, 2= chan*/
    struct buffer *in; /*buffer εισόδου*/
    struct buffer *out; /*buffer εξόδου (προς CHAN)*/
    struct buffer *to_p; /*buffer προς την P*/
    struct buffer*reply_out; /*που στέλνεται το ACK/NACK (decode)*/
    struct ack_slot *ack; /*θέση απάντησης ACK/NACK*/
    int n; 
    double p; 
};


//η συνάρτηση void *run_task τρέχει κάθε thread διαλέγεθ ρόλο από το kind
void *run_task(void *arg){
    struct task *t = arg; /*μετατροπή του void* στον σωστό τύπο*/
    switch (t->kind){
        case 0: encode_loop(t->in, t->out, t->ack, t->n, t->to_p); break;
        case 1: decode_loop(t->in, t->to_p, t->reply_out, t->ack); break; 
        case 2: chan_loop(t->in, t->out, t->p); break;
    }
    return NULL; /*το thread τελείωσε*/
}

//αναγνώριση αριθμών από τα ορίσματα
int parse_double(const char *s, double *out){
    char *end; /*θα δείξει που σταμάτησε η μετατροπή*/
    errno = 0; /*μηδενίζει το errno πριν την κλήση */
    double v = strtod(s, &end);

    //η αποτυχία αν δεν διαβάστει αριθμός ή περισσέψουν χαρακτήρες ή γίνει σφάλμα(πχ υπερχείλιση)
    if(end == s || *end != '\0' || errno != 0)
        return 0; 
    *out = v;
    return 1; 
}

int parse_int(const char *s, int *out){
    char *end;
    errno = 0;
    long v = strtol(s, &end, 10);

    //επιπλέον απορρίπτει n <1 (δεν επιτρέπεται) και υπερβολικά μεγάλο
    if(end == s || *end != '\0' || errno != 0 || v < 1 || v > 1000000)
        return 0;
    *out = (int)v;
    return 1;
}


int main(int argc, char *argv[]) {
    //πιθανότητα αλλοίωσης -1(άκυρη τιμή ώστε ο έλεγχος να το πίασει αν λείπει)
    double p = -1.0; 
    // μεγιστες αποστολές -1 (= δεν δόθηκε ακόμα )
    int n = -1; 

    //ελέγχουμε αν η εντολή έχει ακριβώς 5 λέξεις που χρειάζεται
    if( argc != 5) {
        fprintf(stderr, "Usage: %s -p <probability> -n <attemps>\n", argv[0]);
        return 1;
    }

    //ο βρόχος διαβάζει τα ορίσματα ανά ζευγάρι (σημαία και τιμή)
    for(int i = 1; i < argc; i+=2){
        if(strcmp(argv[i], "-p") == 0){    /*σημαία -p*/
            if(!parse_double(argv[i + 1], &p)){    /*τιμή = επόμενη λέξη*/
                fprintf(stderr, "Usage: %s -p <probability> -n <attempts>\n", argv[0]);
                return 1;
            }
        }
        else if(strcmp( argv[i], "-n") == 0){   /*σημαία -n*/
            if(!parse_int(argv[i + 1], &n)){
                fprintf(stderr, "Usage: %s -p <probability> -n <attempts>\n", argv[0]);
                return 1;
            }
        }
        //για άγνωστη σημαία 
        else{ 
            fprintf(stderr, "Usage: %s -p <probability> -n <attempts>\n", argv[0]);
            return  1;
        }
    }

    // έλεγχος αν έμειναν οι τιμές n και p είναι εκτός ορίων
    if (p < 0.0 || p > 1.0 || n < 1){
        fprintf(stderr, "Usage: %s -p <probability> -n <attempts>\n", argv[0]);
        return  1;
    }

    //printf("Hello, argc = %d\n", argc );
    //printf("p = %.2f, n = %d\n", p, n);

    //δημιουργία κοινώχρηστης μνήμης 
    //δημιουργεί (O_CREAT) το "αρχείο μνήμης" με όνομα SHM_NAME, για ανάγνωση/εγγραφή (O_RDWR)
    //ακόμα το 0666 = δικαιώματα αν δημιουργηθεί (θα επιστρέψει fd ή -1 σε αποτυχία)
    int fd = shm_open(SHM_NAME, O_CREAT | O_RDWR, 0666);
    if(fd == -1){
        perror("shm_open fail");
        return 1;
    }


    //ορίζει το μέγεθος του αρχείου-μνήμης ώστε να χωράει ένα struct shared (αρχικά έχει μέγεθος 0)
    if(ftruncate(fd, sizeof(struct shared)) == -1){
        perror("ftruncate fail");
        return 1;
    }

    //χαρτογραφεί τη μνήμη στην διεργασία και δίνει δείκτη sh
    struct shared *sh = mmap(NULL, sizeof(struct shared), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if(sh == MAP_FAILED){
        perror("mmap fail");
        return 1;
    }

    printf("Shared memory ready (p = %.2f, n = %d)\n", p, n);


    //αρχικοποίηση σημαφόρων
    //πίνακας με 8 δείκτες ένας buffer για να αρχικοποιήσουμε με έναν βρόχο 
    struct buffer *all[8] = {
        &sh->p1_to_enc1,
        &sh->enc1_to_p1,
        &sh->enc1_to_chan,
        &sh->chan_to_enc1,
        &sh->chan_to_enc2,
        &sh->enc2_to_chan,
        &sh->enc2_to_p2,
        &sh->p2_to_enc2
    };

    for(int i = 0; i<8; i++) {
        sem_init(&all[i]->empty, 1, 1);
        sem_init(&all[i]->full, 1, 0);
    }
     
    /*σημαφόροι απάντησης ACK/NACK: 0 = δεν υπάρχει ακόμα απάντηση */
    sem_init(&sh->ack1.ready, 1, 0);
    sem_init(&sh->ack2.ready, 1, 0);


    //ορισμός των tasks (ποιός διαβάζει/γράφει που)

    //ENC1: αποστολή (P1->CHAN) και λήψη (CHAN->P1)
    struct task enc1_a = {0, &sh->p1_to_enc1, &sh->enc1_to_chan, &sh->enc1_to_p1, NULL, &sh->ack1, n, p};
    struct task enc1_b = {1, &sh->chan_to_enc1, NULL,  &sh->enc1_to_p1, &sh->enc1_to_chan, &sh->ack1, n, p};
    //ENC2: αποστολή (P2->CHAN) και λήψη (CHAN->P2)
    struct task enc2_a = {0, &sh->p2_to_enc2, &sh->enc2_to_chan, &sh->enc2_to_p2, NULL, &sh->ack2, n, p};
    struct task enc2_b = {1, &sh->chan_to_enc2, NULL, &sh->enc2_to_p2, &sh->enc2_to_chan, &sh->ack2, n, p};
    //CHAN: ENC1->ENC2 και ENC2->ENCq1
    struct task chan_a = {2, &sh->enc1_to_chan, &sh->chan_to_enc2, NULL, NULL, NULL, n, p};
    struct task chan_b = {2, &sh->enc2_to_chan, &sh->chan_to_enc1, NULL, NULL, NULL, n, p};

    //ζευγή tasks: κάθε γραμμή = μία διεργασία με 2 threads 
    struct task *pairs[3][2] ={
        {&enc1_a, &enc1_b},
        {&chan_a, &chan_b}, 
        {&enc2_a, &enc2_b}
    };


    //δημιουργία των 3 διεργασιών
    for(int k = 0; k < 3; k++){
        pid_t pid = fork();  /*αντιγράφει την διεργασία*/
        if(pid == -1){
            perror("fork fail");
            return 1;
        }
        //παιδί (ENC1, CHAN ή ENC2 ανάλογα με το k)
        if(pid == 0){
            pthread_t t1, t2;
            //ξεκινά με 2 threads, καθένα με το δικό του task
            pthread_create(&t1, NULL, run_task, pairs[k][0]);
            pthread_create(&t2, NULL, run_task, pairs[k][1]);
            //περιμένει (με αναστολή) να τελειώσουν και τα δύο
            pthread_join(t1, NULL);
            pthread_join(t2, NULL);

            return 0; /*το παιδί τελειώνει μετά το TERM*/
        }
        //ο γονέας συνεχίζει τον βρόχο και φτιάχνει το επόμενο παιδί
    }

    // ο γονέας περιμένει τα 3 παιδιά (χωρίς buzy-waiting)
    for(int k=0; k<3; k++){
        wait(NULL);
    }

    /*τελική αποδέσμευση IPC (μόνο ο γονέας αφού τελείωσαν όλοι)*/
    //printf("in enc1-to-chan: %s | %s\n", sh->enc1_to_chan.msg.text, sh->enc1_to_chan.msg.checksum);    
    for (int i = 0; i<8; i++){
        sem_destroy(&all[i]->empty); /*καταστρέφει τους συμαφόρους*/
        sem_destroy(&all[i]->full);
    }
    sem_destroy(&sh->ack1.ready);
    sem_destroy(&sh->ack2.ready);

    munmap(sh, sizeof(struct shared));   /*αφαιρεί τη χαρτογράφηση*/
    close(fd);   /*κλείνει το fd*/
    shm_unlink(SHM_NAME);  /*σβήνει το όνομα της κοινής μνήμης*/

    printf("All processes terminated, IPC removed.\n");

    return 0;
}