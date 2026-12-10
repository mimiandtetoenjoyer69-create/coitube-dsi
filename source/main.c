#include <nds.h>
#include <dswifi9.h>
#include <fat.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <unistd.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <sys/time.h>
#include <sys/stat.h>
#include <nds/cothread.h>

#define W 128
#define H 96
#define FPS 10
#define RATE 16000
#define MAX_ROWS 10
#define CHUNK (W*H*2*FPS+RATE*2)
#define LIMIT (512u*1024u*1024u)
static uint8_t group[CHUNK] __attribute__((aligned(32)));
static uint16_t *screen;
static char query[49], host[40]="192.168.1.2", token[65]="local-demo";
static int port=8765, selected=0, count=0;
static int connected=0, wifi_attempt=0, fat_ok=0;
static const char *config_path="sd:/coitube/server.txt", *demo_path="sd:/coitube/demo.cov", *cache_path="sd:/coitube/cache.tmp";
typedef struct {char id[40], title[96]; char kind;} Item;
static Item rows[MAX_ROWS];
static char message[96]="A: search  X: edit  Y: offline";
static int edit=0;
static const char *keys[]={"1234567890", "QWERTYUIOP", "ASDFGHJKL", "ZXCVBNM.-"};
static void tick(void){cothread_yield_irq(IRQ_VBLANK);}
static void topfill(uint16_t c){for(int i=0;i<256*192;i++)screen[i]=c;}
static void rect(int x,int y,int w,int h,uint16_t c){for(int j=y;j<y+h;j++)for(int i=x;i<x+w;i++)screen[j*256+i]=c;}
static void logo(void){topfill(RGB15(3,3,4)|BIT(15));rect(57,47,142,98,RGB15(26,3,4)|BIT(15));for(int y=0;y<52;y++)for(int x=0;x<y/2;x++){screen[(70+y/2)*256+115+x]=0xffff;screen[(121-y/2)*256+115+x]=0xffff;}}
static void draw(void){consoleClear();printf("\x1b[31m COITUBE \x1b[0m  DSi  v1.2\n");printf(" Search: %.22s\n",query);printf("-------------------------------\n");for(int i=0;i<count;i++)printf("%c%c %.27s\n",i==selected?'>':' ',rows[i].kind,rows[i].title);for(int i=count;i<MAX_ROWS;i++)printf("\n");printf("-------------------------------\n");printf("%.31s\n%.31s\n",message,strlen(message)>31?message+31:"");printf("A search / play    X keyboard\nY offline demo     B clear\nL local  R YouTube search\n");}
static void keyboard(void){consoleClear();printf(" COITUBE | KEYBOARD\n\n %.30s\n\n",query);for(int r=0;r<4;r++){printf(" ");for(size_t i=0;i<strlen(keys[r]);i++)printf("%c  ",keys[r][i]);printf("\n\n");}printf("\n [SPACE]  [BACK]  [DONE]\n\n A done, B backspace\n");}
static void inputkey(char c){size_t n=strlen(query);if(c=='\b'){if(n)query[n-1]=0;}else if(n<sizeof(query)-1){query[n]=c;query[n+1]=0;}}
static void read_config(void){FILE*f=fopen(config_path,"r");if(!f)return;char h[40],t[65];int p;if(fscanf(f,"%39s %d %64s",h,&p,t)==3&&p>0&&p<65536){strcpy(host,h);strcpy(token,t);port=p;}fclose(f);}
static int wifi(void){if(connected)return 1;if(wifi_attempt)return 0;wifi_attempt=1;consoleClear();printf("Connecting saved WiFi...\n");connected=Wifi_InitDefault(WFC_CONNECT|WIFI_ATTEMPT_DSI_MODE);return connected;}
static int send_all(int s,const char *p,size_t n){while(n){int k=send(s,p,n,0);if(k<=0)return 0;p+=k;n-=k;}return 1;}
static int http(const char*path,unsigned *len){if(!wifi())return -1;int s=socket(AF_INET,SOCK_STREAM,0);if(s<0)return -1;struct timeval tv={45,0};setsockopt(s,SOL_SOCKET,SO_RCVTIMEO,&tv,sizeof(tv));setsockopt(s,SOL_SOCKET,SO_SNDTIMEO,&tv,sizeof(tv));struct sockaddr_in a={0};a.sin_family=AF_INET;a.sin_port=htons(port);a.sin_addr.s_addr=inet_addr(host);if(a.sin_addr.s_addr==INADDR_NONE||connect(s,(struct sockaddr*)&a,sizeof(a))<0){close(s);return -1;}char req[512];int n=snprintf(req,sizeof(req),"GET %s HTTP/1.0\r\nHost: %s\r\nX-Coitube-Token: %s\r\nConnection: close\r\n\r\n",path,host,token);if(n<0||n>=(int)sizeof(req)||!send_all(s,req,n)){close(s);return -1;}char hdr[2048];size_t pos=0;while(pos<sizeof(hdr)-1){if(recv(s,hdr+pos,1,0)!=1)break;pos++;if(pos>=4&&!memcmp(hdr+pos-4,"\r\n\r\n",4))break;}hdr[pos]=0;if(pos<4||memcmp(hdr+pos-4,"\r\n\r\n",4)||strncmp(hdr,"HTTP/1.0 200 ",13)){close(s);return -1;}char *cl=strstr(hdr,"\r\nContent-Length: ");if(!cl){close(s);return -1;}unsigned long v=strtoul(cl+18,NULL,10);if(v>LIMIT){close(s);return -1;}*len=(unsigned)v;return s;}
static int receive(int s,void *buf,unsigned n){char*p=buf;while(n){int k=recv(s,p,n,0);if(k<=0)return 0;p+=k;n-=k;}return 1;}
static void encode(char *dst,const char*src){const char *hex="0123456789ABCDEF";while(*src){unsigned char c=*src++;if(isalnum(c)||c=='-'||c=='.')*dst++=c;else{*dst++='%';*dst++=hex[c>>4];*dst++=hex[c&15];}}*dst=0;}
static void search(int yt){char enc[145],path[200],buf[1800];encode(enc,query);snprintf(path,sizeof(path),"/search?mode=%s&q=%s",yt?"youtube":"local",enc);unsigned n;int s=http(path,&n);count=selected=0;if(s<0){strcpy(message,"Server or WiFi unavailable");return;}if(n>=sizeof(buf)||!receive(s,buf,n)){close(s);strcpy(message,"Invalid response");return;}close(s);buf[n]=0;char *line=strtok(buf,"\n");while(line&&count<MAX_ROWS){char *p=strchr(line,'\t');if(p){*p++=0;char *q=strchr(p,'\t');if(q){*q++=0;if(strlen(line)==1&&strlen(p)<sizeof(rows[0].id)){rows[count].kind=line[0];strcpy(rows[count].id,p);snprintf(rows[count].title,sizeof(rows[count].title),"%s",q);count++;}}}line=strtok(NULL,"\n");}strcpy(message,count?"Select with UP/DOWN then A":"No results");}
static int load_group(FILE*f){size_t n=fread(group,1,CHUNK,f);return n==CHUNK?1:(n==0&&feof(f)?0:-1);}
static void frame(int f){const uint16_t*p=(const uint16_t*)(group+RATE*2)+f*W*H;for(int y=0;y<H;y++){uint16_t*a=screen+y*2*256;uint16_t*b=a+256;for(int x=0;x<W;x++){uint16_t c=p[y*W+x]|BIT(15);a[2*x]=a[2*x+1]=b[2*x]=b[2*x+1]=c;}}}
static void play(const char*file){FILE*f=fopen(file,"rb");if(!f){strcpy(message,"Media missing on SD");return;}char magic[8];if(fread(magic,1,8,f)!=8||memcmp(magic,"COIV001\n",8)){fclose(f);strcpy(message,"Invalid video file");return;}consoleClear();printf(" COITUBE PLAYER\n\n B stop | START pause\n\n 128x96 / 10 fps\n");int stop=0,r;while(!stop&&(r=load_group(f))==1){DC_FlushRange(group,RATE*2);int ch=soundPlaySample(group,SoundFormat_16Bit,RATE*2,RATE,100,64,false,0);for(int i=0;i<FPS&&!stop;i++){frame(i);for(int v=0;v<6;v++){tick();scanKeys();int k=keysDown();if(k&KEY_B){stop=1;break;}if(k&KEY_START){if(ch>=0)soundKill(ch);ch=-1;while(1){tick();scanKeys();if(keysDown()&KEY_B){stop=1;break;}if(keysDown()&KEY_START)break;}i=FPS;break;}}}if(ch>=0)soundKill(ch);}fclose(f);logo();strcpy(message,stop?"Playback stopped":"Playback ended");}
static void download_play(const Item*i){if(i->kind!='L'&&i->kind!='Y'){strcpy(message,"Invalid video");return;}if(!fat_ok){strcpy(message,"SD unavailable");return;}char path[100], reply[128];unsigned n;int s;snprintf(path,sizeof(path),"/prepare/%s/%s",i->kind=='Y'?"youtube":"local",i->id);s=http(path,&n);if(s<0||n>=sizeof(reply)){if(s>=0)close(s);strcpy(message,"Preparation unavailable");return;}if(!receive(s,reply,n)){close(s);strcpy(message,"Preparation failed");return;}close(s);reply[n]=0;if(reply[0]=='E'){snprintf(message,sizeof(message),"%.90s",reply+2);return;}snprintf(path,sizeof(path),"/status/%s/%s",i->kind=='Y'?"youtube":"local",i->id);int ready=0;for(int a=0;a<600&&!ready;a++){s=http(path,&n);if(s<0||n>=sizeof(reply)){if(s>=0)close(s);strcpy(message,"Server disconnected");return;}int good=receive(s,reply,n);close(s);if(!good){strcpy(message,"Status failed");return;}reply[n]=0;if(reply[0]=='R'){ready=1;break;}if(reply[0]=='E'){snprintf(message,sizeof(message),"%.90s",reply+2);return;}consoleClear();printf(" COITUBE | preparing video\n\n %.30s\n\n %.30s\n %d seconds\n B back\n",i->title,reply+2,a);for(int v=0;v<60;v++){tick();scanKeys();if(keysDown()&KEY_B){strcpy(message,"Returned to search");return;}}}if(!ready){strcpy(message,"Preparation timed out");return;}snprintf(path,sizeof(path),"/video/%s/%s",i->kind=='Y'?"youtube":"local",i->id);s=http(path,&n);if(s<0||n<8||(n-8)%CHUNK){if(s>=0)close(s);strcpy(message,"Video unavailable");return;}FILE*f=fopen(cache_path,"wb");if(!f){close(s);strcpy(message,"Cannot write SD");return;}unsigned done=0;int ok=1;while(done<n){unsigned step=n-done;if(step>8192)step=8192;if(!receive(s,group,step)||fwrite(group,1,step,f)!=step){ok=0;break;}done+=step;if(done%65536==0||done==n){consoleClear();printf("Buffering... %u / %u KB\nB cancel\n",done/1024,n/1024);tick();scanKeys();if(keysDown()&KEY_B){ok=0;break;}}}close(s);if(fclose(f)!=0)ok=0;if(ok)play(cache_path);else strcpy(message,"Transfer interrupted");remove(cache_path);}
int main(void){videoSetMode(MODE_FB0);vramSetBankA(VRAM_A_LCD);screen=(uint16_t*)VRAM_A;consoleDemoInit();soundEnable();logo();printf("\n\n\n       EXCLUSIV BY COITUBE\n");for(int i=0;i<90;i++)tick();fat_ok=fatInitDefault();if(fat_ok){if(!isDSiMode()){config_path="fat:/coitube/server.txt";demo_path="fat:/coitube/demo.cov";cache_path="fat:/coitube/cache.tmp";}mkdir(isDSiMode()?"sd:/coitube":"fat:/coitube",0777);read_config();}draw();while(1){tick();scanKeys();int k=keysDown();if(edit){if(k&KEY_A){edit=0;draw();}else if(k&KEY_B){inputkey('\b');keyboard();}else if(k&KEY_TOUCH){touchPosition t;touchRead(&t);int r=(t.py/8-4)/2;int col=(t.px/8-1)/3;if(t.py>=32&&t.py<96&&r>=0&&r<4&&col>=0&&col<(int)strlen(keys[r]))inputkey(keys[r][col]);else if(t.py>=104&&t.py<136){if(t.px<76)inputkey(' ');else if(t.px<150)inputkey('\b');else edit=0;}if(edit)keyboard();else draw();}continue;}if(k&KEY_X){edit=1;keyboard();continue;}if(k&KEY_Y){play(demo_path);draw();continue;}if(k&KEY_B){count=selected=0;query[0]=0;strcpy(message,"Ready");}if(k&KEY_UP&&selected>0)selected--;if(k&KEY_DOWN&&selected+1<count)selected++;if(k&KEY_L)search(0);if(k&KEY_R)search(1);if(k&KEY_A){if(count)download_play(&rows[selected]);else search(1);}if(k)draw();}return 0;}
