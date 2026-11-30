#include <stdio.h>
#include <stdlib.h>
#include <string.h>
//shared memory
#include <fcntl.h>
#include <unistd.h>
#include <sys/mman.h>
#include <sys/stat.h>

#include <sys/wait.h>
#include <time.h>

#include <pthread.h>

#include <errno.h>

#include "common.h"

//hash
//ftiaxnontas thn sunarthsh pou pairnei to keimeno kai deinei 32-bit arithmo
unsigned int hash(const char *s){
    unsigned int h = 5381; /*djb2:arxikh timh 5381 (einai h arxikh timh(seed) tou hash (thn epeleje o daniel j bernstein) den jekina apo to 0 giati ta keimena pou jekinanai me 0  den tha ephreazan to hash kai ena kaino keimeno tha edine 0 )*/
    while (*s){
        //to hash trwei to keimeno xarakthra-xarakthra kai kathe bhma anakateuei ton xarakthra me oti uparxei hdh mexri tote
        h = h * 33 + (unsigned char)*s; /*h*33 poll/zei to prohgoumeno apotel kai auto sproxnei ta prohgoumena stoixeia wsteh h thesh tou xarakthra na exei shmaseia(bazoume 33 giati 32+1 ginetai grhgora)
        + (unsigned char)*s : prosthetei thn timh tou trexonta xarakthra. to *s einai o xarakthras stonopoio deixnei o deikths s (xazh shmeiwsh to unsigned char ejasfalizei oti oloi oi xarakthres einai 0-255) */
        s++;
    }
    return h;
}

//corrupt
//testing 
void corrupt(char *s, double p){
    for(int i = 0; s[i] != '\0'; i++){
        double r = (double)rand() / RAND_MAX; /*tuxaios arithmos 0-1*/

        if(r<p) s[i] = 'a' + rand() % 26; /*tuxaio gramma*/ 
    }
}

//(stelnei) pairnei mhnuma apo thn p to stelenei kai perimenei ACK/NACK 
void encode_loop(struct buffer *in, struct buffer *out, struct ack_slot *ack, int n, struct buffer *to_p){
    while(1){
        sem_wait(&in->full);
        struct message m = in->msg; /*antistrofo gia epanametadosh*/
        sem_post(&in->empty);

        if(m.type == TERM){
            sem_wait(&out->empty);
            out->msg = m;
            sem_post(&out->full);
            return;
        }

        m.type = DATA;
        sprintf(m.checksum, "%08x", hash(m.text));

        for(int attempt = 1; attempt <=n; attempt++){
            sem_wait(&out->empty);
            out->msg = m;
            sem_post(&out->full);    
            
            sem_wait(&ack->ready); /*koimatai mexri ACK/NACK*/
            if(ack->reply == ACK) 
                break;
            if(attempt == n){
                //printf("Message not delivered after %d attempts: %s\n", n, m.text);
                struct message f;
                memset(&f, 0, sizeof(f));
                f.type = FAILED;
                strcpy(f.text, m.text); /*poio mhnuma apetuxe*/

                sem_wait(&to_p->empty);
                to_p->msg = f;
                sem_post(&to_p->full);
            }
        }
    }
}

//(pairnei) elegxei checksum prowthei sthn P, stelnei ACK/NACK pisw
void decode_loop(struct buffer *in, struct buffer *to_p, struct buffer *reply_out, struct ack_slot *ack){
    while(1){
        sem_wait(&in->full);
        struct message m = in->msg;
        sem_post(&in->empty);

        if(m.type == TERM){
            sem_wait(&to_p->empty);
            to_p->msg =m;
            sem_post(&to_p->full);
            return;
        }

        if(m.type ==ACK || m.type == NACK){
            /*apanthsh gia diko mas mhnuma: jupna ton apostolea*/
            ack->reply = m.type;
            sem_post(&ack->ready);
            continue;
        }


        char cs[MAX_CHECKSUM +1];
        sprintf(cs, "%08x", hash(m.text));

        struct message r;
        memset(&r, 0, sizeof(r));

        if(strcmp(cs, m.checksum) == 0){
            sem_wait(&to_p->empty);
            to_p->msg = m;
            sem_post(&to_p->full);
            r.type = ACK;
        }
        else {
            r.type = NACK;
            //printf("checksum mismatch, would send NACK\n");
        }

        sem_wait(&reply_out->empty);
        reply_out->msg = r;
        sem_post(&reply_out->full);
    }
}


//kanali pou alloiwnei mono ta DATA
void chan_loop(struct buffer *in, struct buffer *out, double p){
    srand(time(NULL) ^ getpid());
    while(1){
        sem_wait(&in->full);
        struct message m = in->msg;
        sem_post(&in->empty);

        if(m.type == DATA){
            corrupt(m.text, p);
            corrupt(m.checksum, p);
        }

        sem_wait(&out->empty);
        out->msg = m;
        sem_post(&out->full);
        
        if(m.type == TERM)
            return;
    }
}



struct task{
    int kind; /*0 = encode, 1= decode, 2= chan*/
    struct buffer *in;
    struct buffer *out;
    struct buffer *to_p; /*gia encode: buffer pros thn P*/
    struct buffer*reply_out; /*gia decode: pou stelnw ACK/NACK */
    struct ack_slot *ack;
    int n;
    double p;
};

void *run_task(void *arg){
    struct task *t = arg;
    switch (t->kind){
        case 0: encode_loop(t->in, t->out, t->ack, t->n, t->to_p); break;
        case 1: decode_loop(t->in, t->to_p, t->reply_out, t->ack); break; /*gia to decode to to_p einai o buffer pros thn P gia auto to jana xrhsimopoioume*/
        case 2: chan_loop(t->in, t->out, t->p); break;
    }
    return NULL;
}

int parse_double(const char *s, double *out){
    char *end;
    errno = 0;
    double v = strtod(s, &end);
    if(end == s || *end != '\0' || errno != 0)
        return 0; /*apotuxia*/
    *out = v;
    return 1; /*epituxia*/
}

int parse_int(const char *s, int *out){
    char *end;
    errno = 0;
    long v = strtol(s, &end, 10);
    if(end == s || *end != '\0' || errno != 0 || v < 1 || v > 1000000)
        return 0;
    *out = (int)v;
    return 1;
}


int main(int argc, char *argv[]) {
    //pithanothta alloiwshs
    double p = -1.0; /* arxizei apo ena giati an o xrhsths jexasei ena orisma telikos elegxos to pianei*/
    // megistos arithmos prospatheiwn 
    int n = -1; /*den exei dwthei epithdes/ den exei dothei akoma*/

    //elegxos oti exoume tis swstes 5 times gia na trejei to programma
    if( argc != 5) {
        fprintf(stderr, "Usage: %s -p <probability> -n <attemps>\n", argv[0]);
        return 1;
    }

    //o broxos pou tha diabazei ta zeugaria
    for(int i = 1; i < argc; i+=2){
        if(strcmp(argv[i], "-p") == 0){
            if(!parse_double(argv[i + 1], &p)){
                fprintf(stderr, "Usage: %s -p <probability> -n <attempts>\n", argv[0]);
                return 1;
            }
        }
        else if(strcmp( argv[i], "-n") == 0){
            if(!parse_int(argv[i + 1], &n)){
                fprintf(stderr, "Usage: %s -p <probability> -n <attempts>\n", argv[0]);
                return 1;
            }
        }
        else{
            fprintf(stderr, "Usage: %s -p <probability> -n <attempts>\n", argv[0]);
            return  1;
        }
    }

    //last before succes??
    if (p < 0.0 || p > 1.0 || n < 1){
        fprintf(stderr, "Usage: %s -p <probability> -n <attempts>\n", argv[0]);
        return  1;
    }

    //printf("Hello, argc = %d\n", argc );
    //printf("p = %.2f, n = %d\n", p, n);

    //apo edw kai katw prospathises na kaneis shared memory na jereis mporei na exei kapou lathos 
    //xrhsimopioume ta onomata o-creat kai o-rdwr giati οι αριθμοι αλλάζυν ανα σύστημα 
    //epishs to fd einai arithmos pou leitourgei san xerouli gia na mporoume na anaferomaste se auto stis epomenes kleiseis 
    //akoma to 0666 einai ta dikaiwmata pou tha exei h mnhmh otan dhmiourghthei(oloi mporoun na grafoun kai na diabazoun)
    int fd = shm_open(SHM_NAME, O_CREAT | O_RDWR, 0666);
    if(fd == -1){
        perror("shm_open fail");
        return 1;
    }

    //arketa sigourh edw tha exei lathos giati to ftrucate tha kocei to fd analoga me to shared pou den uparxei akoma (uparxei mono se DHLWSH struct)
    //ftruncate kanei arxeio mnhmhs pou deixnei to fd na exei to megethos tou shared (to megalwnei/mikrenei analoga)
    if(ftruncate(fd, sizeof(struct shared)) == -1){
        perror("ftruncate fail");
        return 1;
    }

    //shmantikh shmeiwsh to o_rdwr orizei pws anoigeis to arxeio enw ta prot_ orizoun xartografhsh kai gia auto prepei na sumfwnoun
    //xrhsh map_shared giati theloume na grafontai oi allages sthn koinh mnhmh kai na tis blepoume (den theloume se idiotiko xwro)
    struct shared *sh = mmap(NULL, sizeof(struct shared), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if(sh == MAP_FAILED){
        perror("mmap fail");
        return 1;
    }

    printf("Shared memory ready (p = %.2f, n = %d)\n", p, n);


    //arxikopoihsh shmatoforwn
    //exoume 8 deiktes ena gia kathe buffer wste meta na mporoume na tous arxikopoihsoume me ena broxo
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
    //parathrhsh apo otan balame auto to kommati exoume total 4 kai oxi 0 opws prin 
    //kai auto mas deixnei oti leitourghse kanonika to programma (auto ginetai logo tou sem_init 
    //pou egrace tis arxikes times twn shmaforwn mesa sthn mnhmh ) 
    //to megethos (2624) den allaje pou epishs deixnei oti douleuei swsta to programma afou exoume orisei to megethos me to ftrucate 

    sem_init(&sh->ack1.ready, 1, 0);
    sem_init(&sh->ack2.ready, 1, 0);


    //to pid_t used for storing process ids leei sto man.archlinux.org
    //pid_t pid = fork(); /*creating a new process (called child process) skecou to san dentro tha pw kai h phgh apo thn opoia to peira einai to geeks*/
    
    struct task enc1_a = {0, &sh->p1_to_enc1, &sh->enc1_to_chan, &sh->enc1_to_p1, NULL, &sh->ack1, n, p};
    struct task enc1_b = {1, &sh->chan_to_enc1, NULL,  &sh->enc1_to_p1, &sh->enc1_to_chan, &sh->ack1, n, p};
    struct task enc2_a = {0, &sh->p2_to_enc2, &sh->enc2_to_chan, &sh->enc2_to_p2, NULL, &sh->ack2, n, p};
    struct task enc2_b = {1, &sh->chan_to_enc2, NULL, &sh->enc2_to_p2, &sh->enc2_to_chan, &sh->ack2, n, p};
    struct task chan_a = {2, &sh->enc1_to_chan, &sh->chan_to_enc2, NULL, NULL, NULL, n, p};
    struct task chan_b = {2, &sh->enc2_to_chan, &sh->chan_to_enc1, NULL, NULL, NULL, n, p};

    struct task *pairs[3][2] ={
        {&enc1_a, &enc1_b},
        {&chan_a, &chan_b}, 
        {&enc2_a, &enc2_b}
    };

    
    for(int k = 0; k < 3; k++){
        pid_t pid = fork();
        if(pid == -1){
            perror("fork fail");
            return 1;
        }
        if(pid == 0){
            pthread_t t1, t2;
            pthread_create(&t1, NULL, run_task, pairs[k][0]);
            pthread_create(&t2, NULL, run_task, pairs[k][1]);
            pthread_join(t1, NULL);
            pthread_join(t2, NULL);

            return 0; /*to plano einai oti den tha ftasei pote edw giati oi braxei einai apeiroi */
        }
    }
    for(int k=0; k<3; k++){
        wait(NULL);
    }

    //printf("in enc1-to-chan: %s | %s\n", sh->enc1_to_chan.msg.text, sh->enc1_to_chan.msg.checksum);    
    for (int i = 0; i<8; i++){
        sem_destroy(&all[i]->empty);
        sem_destroy(&all[i]->full);
    }
    sem_destroy(&sh->ack1.ready);
    sem_destroy(&sh->ack2.ready);

    munmap(sh, sizeof(struct shared));
    close(fd);
    shm_unlink(SHM_NAME);

    printf("All processes terminated, IPC removed.\n");

    return 0;
}