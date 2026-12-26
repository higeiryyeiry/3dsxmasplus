#include <3ds.h>
#include <curl/curl.h>
#include <jansson.h>
#include <citro2d.h>
#include <time.h>
#include <malloc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include <math.h>
#include <libavformat/avformat.h>
#include <libavcodec/avcodec.h>
#include <libswscale/swscale.h>
#include <libswresample/swresample.h>
u32 __stacksize__ = 256*1024;
#define API "https://api.gizmott.com/api/"
#define SITE "https://christmasplus.tv"

typedef struct { char *p; size_t n; } Buf;
static struct curl_slist *session;
static volatile bool stop;
static char err[CURL_ERROR_SIZE+64];

static size_t on_data(void *d,size_t s,size_t n,void *u){
  Buf *b=u; size_t l=s*n; if(b->n+l>8<<20) return 0;
  char *p=realloc(b->p,b->n+l+1); if(!p) return 0;
  memcpy(p+b->n,d,l); b->p=p; b->n+=l; p[b->n]=0; return l;
}
static int on_prog(void *u,curl_off_t a,curl_off_t b,curl_off_t c,curl_off_t d){return stop;}
static struct curl_slist *base_headers(void){
  struct curl_slist *h=NULL;
  h=curl_slist_append(h,"Origin: " SITE); h=curl_slist_append(h,"Referer: " SITE "/");
  h=curl_slist_append(h,"website: " SITE); return h;
}
static bool fetch(const char *url,struct curl_slist *h,bool post,Buf *out){
  char ce[CURL_ERROR_SIZE]=""; long code=0; *out=(Buf){0};
  struct curl_slist *tmp=h?NULL:base_headers();
  CURL *c=curl_easy_init();
  curl_easy_setopt(c,CURLOPT_URL,url);
  curl_easy_setopt(c,CURLOPT_HTTPHEADER,h?h:tmp);
  curl_easy_setopt(c,CURLOPT_USERAGENT,"Mozilla/5.0 (Windows NT 10.0; Win64; x64) Chrome/130.0 Safari/537.36");
  curl_easy_setopt(c,CURLOPT_CAINFO,"romfs:/cacert.pem");
  curl_easy_setopt(c,CURLOPT_FOLLOWLOCATION,1L);
  curl_easy_setopt(c,CURLOPT_CONNECTTIMEOUT,20L);
  curl_easy_setopt(c,CURLOPT_TIMEOUT,60L);
  curl_easy_setopt(c,CURLOPT_WRITEFUNCTION,on_data);
  curl_easy_setopt(c,CURLOPT_WRITEDATA,out);
  curl_easy_setopt(c,CURLOPT_NOPROGRESS,0L);
  curl_easy_setopt(c,CURLOPT_XFERINFOFUNCTION,on_prog);
  curl_easy_setopt(c,CURLOPT_ERRORBUFFER,ce);
  if(post) curl_easy_setopt(c,CURLOPT_POSTFIELDS,"");
  CURLcode r=curl_easy_perform(c);
  curl_easy_getinfo(c,CURLINFO_RESPONSE_CODE,&code);
  curl_easy_cleanup(c); curl_slist_free_all(tmp);
  if(r==CURLE_OK && code<400 && out->p) return true;
  if(r!=CURLE_ABORTED_BY_CALLBACK) snprintf(err,sizeof err,"HTTP %ld %s",code,ce); free(out->p); *out=(Buf){0}; return false;
}

/* ---- API ---- */
static const char *str(json_t *o,const char *k,char *tmp){
  json_t *v=json_object_get(o,k);
  if(json_is_string(v)) return json_string_value(v);
  if(json_is_integer(v)){sprintf(tmp,"%" JSON_INTEGER_FORMAT,json_integer_value(v));return tmp;}
  return "";
}
static json_t *get_json(const char *url,struct curl_slist *h,bool post){
  Buf b; if(!fetch(url,h,post,&b)) return NULL;
  json_t *j=json_loads(b.p,0,NULL); free(b.p);
  if(!j) snprintf(err,sizeof err,"Bad reply from server");
  return j;
}
static void header(const char *k,const char *v){
  char line[1200]; snprintf(line,sizeof line,"%s: %s",k,v); session=curl_slist_append(session,line);
}
static bool sign_in(void){
  char t[32],t2[32],id[33],cc[8],ip[64],uid[64];
  json_t *geo=get_json(API "v1/ipinfo",NULL,false); if(!geo) return false;
  snprintf(cc,sizeof cc,"%s",str(geo,"countryCode",t)); snprintf(ip,sizeof ip,"%s",str(geo,"query",t));
  json_decref(geo);
  srand(svcGetSystemTick()); for(int i=0;i<32;i++) id[i]="0123456789abcdef"[rand()&15]; id[32]=0;
  curl_slist_free_all(session); session=base_headers();
  header("pubid","50189"); header("channelid","522"); header("device_type","web");
  header("country_code",*cc?cc:"CA"); header("dev_id",id); header("ip",ip); header("ua","Mozilla/5.0 (Windows NT 10.0; Win64; x64) Chrome/130.0 Safari/537.36");
  json_t *g=get_json(API "v1/account/register/guest",session,true); if(!g) return false;
  const char *u=str(g,"user_id",t); if(!*u) u=str(json_object_get(g,"data"),"user_id",t2);
  snprintf(uid,sizeof uid,"%s",u); header("uid",uid); json_decref(g);
  json_t *a=get_json(API "v1/account/authenticate",session,false); if(!a) return false;
  const char *k=str(a,"token",t); if(!*k) k=str(json_object_get(a,"data"),"token",t2);
  bool ok=*k; if(ok) header("access-token",k); else snprintf(err,sizeof err,"Guest sign-in failed");
  json_decref(a); return ok;
}
static json_t *api(const char *path){
  char url[4096]; snprintf(url,sizeof url,API "%s",path);
  json_t *j=session?get_json(url,session,false):NULL;
  if(!j && sign_in()) j=get_json(url,session,false);
  return j;
}

/* ---- menus ---- */
enum {ROW,SHOW,VIDEO,LIVE,LIVEMENU,ALL,SURPRISE,SEARCH};
typedef struct {int type; char label[64],a[1536],b[64],fb[1536];} Item;
typedef struct {Item *v; int n;} List;
static void add(List *l,int type,const char *label,const char *a,const char *b){
  if(l->n>=2000) return;
  for(int i=0;i<l->n;i++) if(l->v[i].type==type && !strcmp(l->v[i].a,a) && !strcmp(l->v[i].b,b)) return;
  Item *v=realloc(l->v,(l->n+1)*sizeof *v); if(!v) return; l->v=v;
  Item *it=&v[l->n++]; it->type=type;
  snprintf(it->label,sizeof it->label,"%s",label);
  snprintf(it->a,sizeof it->a,"%s",a); snprintf(it->b,sizeof it->b,"%s",b); *it->fb=0;
}
static void walk(json_t *n,int want,const char *show,List *l){
  size_t i; const char *k; json_t *v; char t1[32],t2[32];
  if(json_is_array(n)){json_array_foreach(n,i,v) walk(v,want,show,l); return;}
  if(!json_is_object(n)) return;
  bool locked=json_is_true(json_object_get(n,"is_locked"));
  if(want==SHOW && !locked){
    const char *id=str(n,"show_id",t1),*name=str(n,"show_name",t2);
    if(*id && *name) add(l,SHOW,name,id,"");
  }
  if(want==LIVE){
    char t3[32]; const char *id=str(n,"channel_id",t3),*link=str(n,"live_link",t1),*name=str(n,"channel_name",t2);
    if(!*name) name=str(n,"name",t2);
    if(!*name) name=str(n,"title",t2);
    if(*id && *name){
      int k=0; while(k<l->n && strcmp(l->v[k].b,id)) k++;
      if(k==l->n) add(l,LIVE,name,link,id);
      else if(!*l->v[k].a) snprintf(l->v[k].a,sizeof l->v[k].a,"%s",link);
    }
  }
  if(want==VIDEO){
    json_array_foreach(json_object_get(n,"videos"),i,v){
      if(json_is_true(json_object_get(v,"is_locked"))) continue;
      const char *van=str(v,"vanity_url",t1);
      if(!*van) van=str(v,"video_vanity_url",t1);
      if(!*van) van=str(n,"show_vanity_url",t1);
      if(!*van) van=str(n,"vanity_url",t1);
      char clean[512]; snprintf(clean,sizeof clean,"%s",van);
      size_t len=strlen(clean); while(len && clean[len-1]=='/') clean[--len]=0;
      char *s=strrchr(clean,'/'); const char *name=str(v,"video_title",t2);
      const char *direct=json_string_value(json_object_get(v,"video_time"));
      bool web=direct && !strncmp(direct,"http",4); int before=l->n;
      if(*clean){
        add(l,VIDEO,*name?name:"Play",s?s+1:clean,show);
        if(web && l->n>before) snprintf(l->v[before].fb,sizeof l->v[before].fb,"%s",direct);
      } else if(web) add(l,VIDEO,*name?name:"Play",direct,"");
    }
  }
  json_object_foreach(n,k,v) walk(v,want,show,l);
}

/* ---- HLS download thread ---- */
#define SLOTS 3
static Buf slot[SLOTS]; static LightSemaphore full,empty;
static volatile bool done; static char playlist[4096]; static struct curl_slist *play_hdr;

static void join(const char *base,const char *ref,char *out,size_t n){
  if(strstr(ref,"://")){snprintf(out,n,"%s",ref);return;}
  const char *host=strstr(base,"://"); host=host?host+3:base;
  const char *q=strchr(base,'?'),*end=q?q:base+strlen(base);
  if(*ref=='/'){const char *s=strchr(host,'/'); if(s) end=s;}
  else {while(end>host && end[-1]!='/') end--;}
  snprintf(out,n,"%.*s%s",(int)(end-base),base,ref);
}
static bool take(LightSemaphore *s){
  while(LightSemaphore_TryAcquire(s,1)){ if(stop) return false; svcSleepThread(10000000); }
  return true;
}
static void downloader(void *arg){
  long next=-1; int w=0; char url[4096];
  while(!stop){
    Buf m; if(!fetch(playlist,play_hdr,false,&m)) break;
    if(strstr(m.p,"#EXT-X-STREAM-INF")){          /* master: smallest video */
      long best=0x7fffffff,bw=0; bool video=false; char pick[4096]="",*save;
      for(char *s=strtok_r(m.p,"\r\n",&save);s;s=strtok_r(NULL,"\r\n",&save)){
        if(!strncmp(s,"#EXT-X-STREAM-INF",17)){
          char *x=strstr(s,"BANDWIDTH="); bw=x?atol(x+10):0; video=strstr(s,"RESOLUTION=")!=NULL;
        } else if(*s!='#' && (!*pick || (video && bw<best))){
          if(video) best=bw; join(playlist,s,pick,sizeof pick);
        }
      }
      free(m.p); if(!*pick) break; strcpy(playlist,pick); continue;
    }
    if((strstr(m.p,"#EXT-X-KEY") && !strstr(m.p,"METHOD=NONE")) || strstr(m.p,"#EXT-X-MAP")){
      snprintf(err,sizeof err,"Stream is encrypted or fMP4: not supported"); free(m.p); break;
    }
    bool end=strstr(m.p,"#EXT-X-ENDLIST"); char *x=strstr(m.p,"#EXT-X-MEDIA-SEQUENCE:"),*save;
    long seq=x?atol(x+22):0;
    if(next<0 && !end){ /* live: start near the edge */
      int count=0; for(char *s=m.p;(s=strstr(s,"#EXTINF"));s++) count++;
      next=seq+(count>3?count-3:0);
    }
    for(char *s=strtok_r(m.p,"\r\n",&save);s && !stop;s=strtok_r(NULL,"\r\n",&save)){
      if(*s=='#') continue;
      if(seq++<next) continue;
      join(playlist,s,url,sizeof url);
      Buf b; if(!take(&empty)) break;
      if(!fetch(url,play_hdr,false,&b)){stop=true;break;}
      slot[w]=b; w=(w+1)%SLOTS; next=seq; LightSemaphore_Release(&full,1);
    }
    free(m.p); if(end) break;
    for(int i=0;i<200 && !stop;i++) svcSleepThread(10000000);
  }
  done=true;
}
static int rd; static size_t pos;
static int read_ts(void *u,uint8_t *dst,int n){
  while(LightSemaphore_TryAcquire(&full,1)){ if(stop||done) return AVERROR_EOF; svcSleepThread(5000000); }
  size_t left=slot[rd].n-pos; if((size_t)n>left) n=left;
  memcpy(dst,slot[rd].p+pos,n); pos+=n;
  if(pos==slot[rd].n){free(slot[rd].p); slot[rd].p=NULL; rd=(rd+1)%SLOTS; pos=0; LightSemaphore_Release(&empty,1);}
  else LightSemaphore_Release(&full,1);
  return n;
}
/* ---- GUI ---- */
#define RGB(r,g,b) C2D_Color32(r,g,b,255)
#define WHITE RGB(255,255,255)
#define RED RGB(178,34,52)
#define GREEN RGB(24,112,62)
#define GOLD RGB(255,210,90)
static C3D_RenderTarget *top,*bot; static C2D_TextBuf tbuf; static C3D_Tex tex;
static float fx[90],fy[90]; static u32 tick;
static void text(const char *s,float x,float y,float sc,u32 col,bool centre){
  C2D_Text t; C2D_TextParse(&t,tbuf,s); C2D_TextOptimize(&t);
  C2D_DrawText(&t,C2D_WithColor|(centre?C2D_AlignCenter:0),x,y,0,sc,sc,col);
}
static void snow(int w){
  for(int i=0;i<90;i++){
    float y=fy[i]+tick*(0.3f+(i%5)*0.15f); y-=240*(int)(y/240);
    float x=fx[i]+8*sinf(tick*0.02f+i); if(x<w) C2D_DrawCircleSolid(x,y,0,1+i%3*0.6f,C2D_Color32(255,255,255,200));
  }
}
static void begin(u8 sync){
  C3D_FrameBegin(sync); C2D_TextBufClear(tbuf); tick++;
}
static void screen(C3D_RenderTarget *t,int w){
  C2D_TargetClear(t,RGB(8,14,40)); C2D_SceneBegin(t);
  C2D_DrawRectangle(0,0,0,w,240,RGB(8,14,40),RGB(8,14,40),RGB(34,58,110),RGB(34,58,110));
}
static void tree(float x,float y){
  C2D_DrawRectSolid(x-6,y+84,0,12,16,RGB(100,62,30));
  for(int i=0;i<3;i++) C2D_DrawTriangle(x,y+i*22,GREEN,x-26-i*10,y+44+i*22,GREEN,x+26+i*10,y+44+i*22,GREEN,0);
  for(int i=0;i<9;i++) C2D_DrawCircleSolid(x-28+(i*23)%57,y+34+(i*17)%48,0,3,((i+tick/20)%3)==0?RED:((i+tick/20)%3)==1?GOLD:RGB(80,190,255));
  C2D_DrawCircleSolid(x,y,0,6,GOLD);
}
static void scene(const char *big,const char *small){
  screen(top,400);
  C2D_DrawCircleSolid(348,38,0,20,RGB(250,244,200));
  C2D_DrawEllipseSolid(-80,190,0,360,120,RGB(205,220,240));
  C2D_DrawEllipseSolid(150,200,0,360,110,WHITE);
  tree(58,108); tree(350,120); snow(400);
  text("Christmas Plus",200,18,1.3f,RED,true); text("Christmas Plus",198,16,1.3f,WHITE,true);
  C2D_DrawRectSolid(60,82,0,280,62,C2D_Color32(0,0,0,150));
  text(big,200,90,0.65f,GOLD,true); text(small,200,116,0.5f,WHITE,true);
}
static void status(const char *msg){
  begin(C3D_FRAME_SYNCDRAW); scene(msg,"Please wait");
  screen(bot,320); snow(320); text(msg,160,110,0.6f,WHITE,true); C3D_FrameEnd(0);
}
static void show_frame(int w,int h){
  Tex3DS_SubTexture sub={w,h,0,1,w/512.0f,1-h/256.0f}; C2D_Image img={&tex,&sub};
  begin(0);
  C2D_TargetClear(top,RGB(0,0,0)); C2D_SceneBegin(top); C2D_DrawImageAt(img,(400-w)/2,(240-h)/2,0,NULL,1,1);
  screen(bot,320); snow(320); text("Now playing",160,80,0.8f,GOLD,true);
  text("A  pause      B  stop",160,130,0.6f,WHITE,true); C3D_FrameEnd(0);
}

static void keys(void){
  hidScanInput(); u32 k=hidKeysDown();
  if(k&KEY_B || !aptMainLoop()) stop=true;
  if(k&KEY_A) ndspChnSetPaused(0,!ndspChnIsPaused(0));
}

/* ---- decode and show ---- */
#define WAVES 48
static ndspWaveBuf wave[WAVES]; static s16 *pcm; static int wi;
static void audio(SwrContext *sw,AVFrame *f){
  ndspWaveBuf *b=&wave[wi];
  while((b->status==NDSP_WBUF_QUEUED||b->status==NDSP_WBUF_PLAYING) && !stop){keys();svcSleepThread(2000000);}
  if(stop) return;
  uint8_t *out=(uint8_t*)(pcm+wi*4096*2);
  int n=swr_convert(sw,&out,4096,(const uint8_t**)f->extended_data,f->nb_samples);
  if(n<=0) return;
  b->data_pcm16=(s16*)out; b->nsamples=n; DSP_FlushDataCache(out,n*4);
  ndspChnWaveBufAdd(0,b); wi=(wi+1)%WAVES;
}
static void video(struct SwsContext **sws,AVFrame *f,u16 *rgb){
  int w=400,h=f->height*400/f->width; if(h>240){h=240;w=f->width*240/f->height;}
  w&=~1; h&=~1;
  *sws=sws_getCachedContext(*sws,f->width,f->height,f->format,w,h,AV_PIX_FMT_RGB565LE,SWS_FAST_BILINEAR,0,0,0);
  if(!*sws) return;
  uint8_t *dst[4]={(uint8_t*)rgb}; int line[4]={w*2};
  sws_scale(*sws,(const uint8_t* const*)f->data,f->linesize,0,f->height,dst,line);
  u16 *out=tex.data;
  for(int y=0;y<h;y++) for(int x=0;x<w;x++){
    int m=(x&1)|((y&1)<<1)|((x&2)<<1)|((y&2)<<2)|((x&4)<<2)|((y&4)<<3);
    out[(((y>>3)*64+(x>>3))<<6)+m]=rgb[y*w+x];
  }
  C3D_TexFlush(&tex); show_frame(w,h);
}
static void play(void){
  status("Buffering...");
  stop=done=false; rd=wi=0; pos=0; *err=0; memset(slot,0,sizeof slot); memset(wave,0,sizeof wave);
  LightSemaphore_Init(&full,0,SLOTS); LightSemaphore_Init(&empty,SLOTS,SLOTS);
  Thread t=threadCreate(downloader,NULL,128*1024,0x2F,-2,false);
  if(!t){snprintf(err,sizeof err,"Could not start thread");return;}
  AVFormatContext *fc=avformat_alloc_context();
  fc->pb=avio_alloc_context(av_malloc(32768),32768,0,NULL,read_ts,NULL,NULL);
  AVIOContext *io=fc->pb;
  AVCodecContext *dec[2]={0}; int idx[2]={-1,-1};
  SwrContext *sw=NULL; struct SwsContext *sws=NULL;
  AVPacket *pk=av_packet_alloc(); AVFrame *f=av_frame_alloc(); u16 *rgb=malloc(400*240*2);
  bool open=avformat_open_input(&fc,NULL,av_find_input_format("mpegts"),NULL)>=0;
  if(open && avformat_find_stream_info(fc,NULL)>=0){
    for(int k=0;k<2;k++){
      const AVCodec *c=NULL;
      idx[k]=av_find_best_stream(fc,k?AVMEDIA_TYPE_AUDIO:AVMEDIA_TYPE_VIDEO,-1,-1,&c,0);
      if(idx[k]<0||!c) continue;
      dec[k]=avcodec_alloc_context3(c);
      avcodec_parameters_to_context(dec[k],fc->streams[idx[k]]->codecpar);
      dec[k]->flags2|=AV_CODEC_FLAG2_FAST; dec[k]->skip_loop_filter=AVDISCARD_ALL;
      if(avcodec_open2(dec[k],c,NULL)<0) avcodec_free_context(&dec[k]);
    }
    if(dec[1]){
      AVChannelLayout st=AV_CHANNEL_LAYOUT_STEREO;
      swr_alloc_set_opts2(&sw,&st,AV_SAMPLE_FMT_S16,32000,&dec[1]->ch_layout,dec[1]->sample_fmt,dec[1]->sample_rate,0,NULL);
      swr_init(sw);
      ndspChnReset(0); ndspChnSetFormat(0,NDSP_FORMAT_STEREO_PCM16); ndspChnSetRate(0,32000);
    }
    double first=-1; u64 t0=0;
    while(!stop && av_read_frame(fc,pk)>=0){
      int k=pk->stream_index==idx[0]?0:pk->stream_index==idx[1]?1:-1;
      if(k>=0 && dec[k] && avcodec_send_packet(dec[k],pk)>=0)
        while(!stop && avcodec_receive_frame(dec[k],f)>=0){
          double now=f->best_effort_timestamp*av_q2d(fc->streams[idx[k]]->time_base);
          if(first<0){first=now;t0=osGetTime();}
          if(k){audio(sw,f);continue;}
          double late=(osGetTime()-t0)/1000.0-(now-first);
          while(late<0 && late>-5 && !stop){keys();svcSleepThread(2000000);late=(osGetTime()-t0)/1000.0-(now-first);}
          while(ndspChnIsPaused(0) && !stop){keys();svcSleepThread(20000000);t0=osGetTime()-(u64)((now-first)*1000);}
          if(late>1||late<-5){t0=osGetTime();first=now;late=0;}
          if(late<0.1) video(&sws,f,rgb);
        }
      av_packet_unref(pk); keys();
    }
  } else if(!*err) snprintf(err,sizeof err,"Could not read the video");
  stop=true; threadJoin(t,U64_MAX); threadFree(t);
  ndspChnReset(0); for(int i=0;i<SLOTS;i++) free(slot[i].p);
  if(open) avformat_close_input(&fc); else avformat_free_context(fc);
  av_freep(&io->buffer); avio_context_free(&io);
  avcodec_free_context(&dec[0]); avcodec_free_context(&dec[1]);
  stop=false; swr_free(&sw); sws_freeContext(sws); av_packet_free(&pk); av_frame_free(&f); free(rgb);
}
static void play_item(Item *it){
  char url[4096]; *err=0;
  if(it->type==LIVE){
    const char *paths[]={"v1/fastchannel/details/%s","v1/fastchannel/%s"};
    for(int p=0;p<2 && strncmp(it->a,"http",4);p++){
      snprintf(url,sizeof url,paths[p],it->b); json_t *j=api(url); List f={0};
      walk(j,LIVE,"",&f);
      for(int k=0;k<f.n;k++) if(!strcmp(f.v[k].b,it->b)) snprintf(it->a,sizeof it->a,"%s",f.v[k].a);
      free(f.v); json_decref(j);
    }
    if(strncmp(it->a,"http",4)){snprintf(err,sizeof err,"No stream address for this channel");return;}
    snprintf(playlist,sizeof playlist,"%s",it->a); play_hdr=NULL; *err=0; play(); return;
  }
  char stream[2048]="";
  if(!strncmp(it->a,"http",4)) snprintf(stream,sizeof stream,"%s",it->a);
  else {
    char *v=curl_easy_escape(NULL,it->a,0);
    snprintf(url,sizeof url,"v2/video/details/%s?show_id=%s",v,it->b); curl_free(v);
    json_t *j=api(url);
    json_t *d=json_object_get(j,"data"),*r; size_t i; char t[32];
    json_array_foreach(json_object_get(d,"resolutions"),i,r)
      if(!strcmp(str(r,"type",t),"auto")) snprintf(stream,sizeof stream,"%s",str(r,"url",t));
    if(!*stream) snprintf(stream,sizeof stream,"%s",str(d,"video_time",t));
    json_decref(j);
    if(strncmp(stream,"http",4)) snprintf(stream,sizeof stream,"%s",it->fb);
  }
  if(strncmp(stream,"http",4)){snprintf(err,sizeof err,"No video address");return;}
  *err=0; char *e=curl_easy_escape(NULL,stream,0);
  snprintf(url,sizeof url,"v1/playlistV2/generateToken?id=%s",e);
  json_t *j=api(url); char t[32];
  const char *tok=j?str(j,"data",t):"";
  if(*tok){
    char *k=curl_easy_escape(NULL,tok,0);
    snprintf(playlist,sizeof playlist,API "v1/playlistV2/playlist.m3u8?id=%s&token=%s&type=video&pubid=50189",e,k);
    curl_free(k); play_hdr=session; play();
  } else if(!*err) snprintf(err,sizeof err,"No playback token");
  json_decref(j); curl_free(e);
}

static void menu(List *l,const char *title);
static bool quit;
static int by_title(const void *a,const void *b){
  const char *x=((const Item*)a)->label,*y=((const Item*)b)->label;
  const char *art[]={"the ","a ","an "};
  for(int i=0;i<3;i++){
    if(!strncasecmp(x,art[i],strlen(art[i]))) x+=strlen(art[i]);
    if(!strncasecmp(y,art[i],strlen(art[i]))) y+=strlen(art[i]);
  }
  return strcasecmp(x,y);
}
static void category(const char *name,const char *key,List *l){
  json_t *j;
  if(*key){
    char path[640],*k=curl_easy_escape(NULL,key,0);
    snprintf(path,sizeof path,"v2/category/%s",k); curl_free(k);
    if((j=api(path))) walk(j,SHOW,"",l);
  } else if((j=api("v2/home"))){
    size_t i; json_t *r; char t[32];
    json_array_foreach(json_object_get(j,"data"),i,r)
      if(!strcmp(str(r,"category_name",t),name)) walk(r,SHOW,"",l);
  } else return;
  json_decref(j);
}
static void rows(List *l){
  json_t *j=api("v2/home"),*r; size_t i; char t[32],t2[32];
  json_array_foreach(json_object_get(j,"data"),i,r){
    const char *n=str(r,"category_name",t);
    if(!*n || !strcmp(str(r,"type",t2),"FASTCHANNELS")) continue;
    bool more=!strcasecmp(str(r,"show_all_needed",t2),"true") || json_is_true(json_object_get(r,"show_all_needed"));
    add(l,ROW,n,n,more?str(r,"key",t2):"");
  }
  json_decref(j);
}
static void everything(List *out,const char *term){
  List r={0},all={0}; rows(&r);
  for(int i=0;i<r.n && aptMainLoop();i++){
    char msg[64]; snprintf(msg,sizeof msg,"Loading titles %d/%d",i+1,r.n); status(msg);
    category(r.v[i].a,r.v[i].b,&all);
  }
  for(int i=0;i<all.n;i++){
    char a[64],b[64]; snprintf(a,64,"%s",all.v[i].label); snprintf(b,64,"%s",term);
    for(char *p=a;*p;p++) *p=tolower((unsigned char)*p);
    for(char *p=b;*p;p++) *p=tolower((unsigned char)*p);
    if(strstr(a,b)) add(out,SHOW,all.v[i].label,all.v[i].a,"");
  }
  if(out->n) qsort(out->v,out->n,sizeof *out->v,by_title);
  free(r.v); free(all.v);
}
static void open_item(Item *it){
  if(it->type==VIDEO||it->type==LIVE){play_item(it);return;}
  List l={0}; char path[640],term[64]=""; json_t *j=NULL;
  if(it->type==SEARCH){
    SwkbdState kb; swkbdInit(&kb,SWKBD_TYPE_NORMAL,2,40); swkbdSetHintText(&kb,"Movie or show title");
    if(swkbdInputText(&kb,term,sizeof term)!=SWKBD_BUTTON_CONFIRM || !*term) return;
  }
  status("Loading...");
  if(it->type==ROW) category(it->a,it->b,&l);
  else if(it->type==ALL||it->type==SEARCH) everything(&l,term);
  else if(it->type==SURPRISE){
    if((j=api("v2/home"))){
      List pool={0}; walk(j,SHOW,"",&pool); srand(time(NULL)^svcGetSystemTick());
      for(int left=pool.n;left>0 && l.n<5;left--){
        int p=rand()%left; add(&l,SHOW,pool.v[p].label,pool.v[p].a,""); pool.v[p]=pool.v[left-1];
      }
      free(pool.v);
    }
  } else if(it->type==SHOW){
    snprintf(path,sizeof path,"v1/show/%s",it->a); if((j=api(path))) walk(j,VIDEO,it->a,&l);
  } else if((j=api("v1/schedule/fastchannelsv2?timezone=America%2FSt_Johns"))) walk(j,LIVE,"",&l);
  json_decref(j); menu(&l,it->label); free(l.v);
}
static void menu(List *l,const char *title){
  int sel=0; hidSetRepeatParameters(20,5);
  if(!l->n && !*err) snprintf(err,sizeof err,"Nothing here");
  while(aptMainLoop()){
    hidScanInput(); u32 k=hidKeysDown(),rep=hidKeysDownRepeat(); bool go=k&KEY_A;
    if(k&KEY_START) quit=true;
    if(quit || k&KEY_B) break;
    int first=sel/6*6;
    if(k&KEY_TOUCH){
      touchPosition tp; hidTouchRead(&tp); int row=(tp.py-32)/31;
      if(tp.py>=32 && row<6 && first+row<l->n){go=sel==first+row; sel=first+row;}
    }
    if(l->n){
      int d=rep&KEY_DOWN?1:rep&KEY_UP?-1:rep&KEY_RIGHT?6:rep&KEY_LEFT?-6:0;
      if(d){sel=((sel+d)%l->n+l->n)%l->n; *err=0;}
      if(go){*err=0; open_item(&l->v[sel]); if(quit) break; continue;}
    }
    first=sel/6*6;
    char count[32]; snprintf(count,sizeof count,"%d of %d",l->n?sel+1:0,l->n);
    begin(C3D_FRAME_SYNCDRAW);
    scene(title,l->n?count:"");
    if(*err){char e[60]; snprintf(e,sizeof e,"%.55s",err); text(e,200,160,0.45f,RED,true);}
    screen(bot,320); snow(320);
    for(int x=0;x<320;x+=20) C2D_DrawRectSolid(x,0,0,20,26,(x/20)&1?WHITE:RED);
    C2D_DrawRectSolid(60,2,0,200,22,GREEN); text("Pick something",160,4,0.55f,WHITE,true);
    for(int i=first;i<l->n && i<first+6;i++){
      float y=32+(i-first)*31; char lab[36]; snprintf(lab,sizeof lab,"%.34s",l->v[i].label);
      C2D_DrawRectSolid(8,y,0,304,28,i==sel?GOLD:C2D_Color32(255,255,255,45));
      text(lab,18,y+6,0.55f,i==sel?RGB(60,10,10):WHITE,false);
    }
    text("A/tap open  B back  < > page  START exit",160,222,0.4f,WHITE,true);
    C3D_FrameEnd(0);
  }
  *err=0;
}
int main(void){
  gfxInitDefault(); C3D_Init(C3D_DEFAULT_CMDBUF_SIZE); C2D_Init(C2D_DEFAULT_MAX_OBJECTS); C2D_Prepare();
  top=C2D_CreateScreenTarget(GFX_TOP,GFX_LEFT); bot=C2D_CreateScreenTarget(GFX_BOTTOM,GFX_LEFT);
  tbuf=C2D_TextBufNew(4096); C3D_TexInit(&tex,512,256,GPU_RGB565); C3D_TexSetFilter(&tex,GPU_LINEAR,GPU_LINEAR);
  for(int i=0;i<90;i++){fx[i]=rand()%400; fy[i]=rand()%240;}
  osSetSpeedupEnable(true); romfsInit();
  u32 *soc=memalign(0x1000,0x100000); socInit(soc,0x100000);
  curl_global_init(CURL_GLOBAL_ALL);
  if(R_FAILED(ndspInit())){
    while(aptMainLoop()){hidScanInput(); if(hidKeysDown()&KEY_START) return 0; status("Dump DSP firmware, then press START");}
    return 0;
  }
  ndspSetOutputMode(NDSP_OUTPUT_STEREO);
  pcm=linearAlloc(WAVES*4096*4);
  List l={0}; status("Signing in as guest...");
  add(&l,LIVEMENU,"Live TV","1",""); add(&l,SURPRISE,"Surprise me","2","");
  add(&l,ALL,"All titles A-Z","3",""); add(&l,SEARCH,"Search","4","");
  rows(&l);
  menu(&l,"Happy holidays!");
  ndspExit(); socExit(); romfsExit(); C2D_Fini(); C3D_Fini(); gfxExit(); return 0;
}
