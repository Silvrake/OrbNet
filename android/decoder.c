// Android JNI bridge. Only the caller's MediaDataSource supplies bytes.
#include <jni.h>
#include <android/native_window_jni.h>
#include <stdint.h>
#include <errno.h>
#include <libavformat/avformat.h>
#include <libavcodec/avcodec.h>
#include <libswscale/swscale.h>
#include <libswresample/swresample.h>

#define BUF 32768
typedef struct {
    JNIEnv *env;
    jobject self,source;
    jmethodID read,ready,control,video,audio,picture,stop;
    jbyteArray bytes;
    int64_t offset,length,origin;
    int thumb,target,frames;
    struct SwsContext *scale;
    SwrContext *resample;
} Session;

static int interrupted(void *ctx) {
    Session *s=ctx;
    JNIEnv *e=s->env;
    return (*e)->ExceptionCheck(e)||(*e)->CallBooleanMethod(e,s->self,s->stop);
}
static int read_bytes(void *ctx,uint8_t *dst,int size){
    Session *s=ctx;
    JNIEnv *e=s->env;
    if(interrupted(ctx))return AVERROR_EXIT;
    int count=FFMIN(size,BUF);
    int n=(*e)->CallIntMethod(e,s->source,s->read,(jlong)s->offset,s->bytes,0,count);
    if((*e)->ExceptionCheck(e)){(*e)->ExceptionClear(e);return AVERROR(EIO);}
    if(n<=0||n>count)return AVERROR_EOF;
    (*e)->GetByteArrayRegion(e,s->bytes,0,n,(jbyte*)dst);
    s->offset+=n;
    return n;
}
static int64_t seek_bytes(void *ctx,int64_t off,int whence){
    Session *s=ctx;
    whence&=~AVSEEK_FORCE;
    if(whence==AVSEEK_SIZE){
        if(s->length<0){
            jclass cls=(*s->env)->GetObjectClass(s->env,s->source);
            jmethodID size=(*s->env)->GetMethodID(s->env,cls,"getSize","()J");
            s->length=(*s->env)->CallLongMethod(s->env,s->source,size);
            (*s->env)->DeleteLocalRef(s->env,cls);
        }
        return s->length>=0?s->length:AVERROR(ENOSYS);
    }
    if(whence==SEEK_CUR)off=av_sat_add64(s->offset,off);
    else if(whence==SEEK_END&&s->length>=0)off=av_sat_add64(s->length,off);
    else if(whence!=SEEK_SET)return AVERROR(EINVAL);
    if(off<0||(s->length>=0&&off>s->length))return AVERROR(EINVAL);
    return s->offset=off;
}
static AVCodecContext *open_codec(AVStream *st,int thumb){
    const AVCodec *codec=avcodec_find_decoder(st->codecpar->codec_id);
    if(!codec)return NULL;
    AVCodecContext *c=avcodec_alloc_context3(codec);
    if(!c)return NULL;
    int ok=avcodec_parameters_to_context(c,st->codecpar);
    c->thread_count=thumb?1:3;
    c->max_pixels=4096*2304;
    c->pkt_timebase=st->time_base;
    if(ok<0||avcodec_open2(c,codec,NULL)<0)avcodec_free_context(&c);
    return c;
}
static int draw(Session *s,AVFrame *f,int ms){
    JNIEnv *e=s->env;
    if(f->width<=0||f->height<=0)return -1;
    int w=f->width,h=f->height;
    if(s->thumb){
        double ratio=FFMIN(1.,FFMIN(320./w,180./h));
        w=FFMAX(1,(int)(w*ratio));h=FFMAX(1,(int)(h*ratio));
    }
    s->scale=sws_getCachedContext(s->scale,f->width,f->height,f->format,w,h,
        s->thumb?AV_PIX_FMT_BGRA:AV_PIX_FMT_RGBA,SWS_FAST_BILINEAR,NULL,NULL,NULL);
    if(!s->scale)return -1;
    int stride[4]={w*4};uint8_t *pixels[4]={0};
    if(s->thumb){
        pixels[0]=av_malloc((size_t)w*h*4+64);
        if(!pixels[0])return -1;
        int rows=sws_scale(s->scale,(const uint8_t *const*)f->data,f->linesize,0,f->height,pixels,stride);
        jintArray rgb=(*e)->NewIntArray(e,w*h);
        if(rgb&&rows==h){
            (*e)->SetIntArrayRegion(e,rgb,0,w*h,(jint*)pixels[0]);
            (*e)->CallVoidMethod(e,s->self,s->picture,rgb,w,h);
        }
        av_free(pixels[0]);
        return rgb&&rows==h?1:-1;
    }
    jobject surface=(*e)->CallObjectMethod(e,s->self,s->video,ms,w,h);
    if(!surface)return 0;
    ANativeWindow *win=ANativeWindow_fromSurface(e,surface);
    (*e)->DeleteLocalRef(e,surface);
    if(!win)return 0;
    if(ANativeWindow_getWidth(win)!=w||ANativeWindow_getHeight(win)!=h||
       ANativeWindow_getFormat(win)!=WINDOW_FORMAT_RGBA_8888)
        ANativeWindow_setBuffersGeometry(win,w,h,WINDOW_FORMAT_RGBA_8888);
    ANativeWindow_Buffer b;
    if(ANativeWindow_lock(win,&b,NULL)==0){
        if(b.width==w&&b.height==h&&b.format==WINDOW_FORMAT_RGBA_8888){
            pixels[0]=b.bits;stride[0]=b.stride*4;
            if(sws_scale(s->scale,(const uint8_t *const*)f->data,f->linesize,0,h,pixels,stride)==h)s->frames++;
        }
        ANativeWindow_unlockAndPost(win);
    }
    ANativeWindow_release(win);
    return 0;
}
static int sound(Session *s,AVFrame *f,int ms){
    JNIEnv *e=s->env;
    AVChannelLayout stereo=AV_CHANNEL_LAYOUT_STEREO;
    if(!s->resample){
        if(swr_alloc_set_opts2(&s->resample,&stereo,AV_SAMPLE_FMT_S16,48000,
            &f->ch_layout,f->format,f->sample_rate,0,NULL)<0||swr_init(s->resample)<0)return -1;
    }
    int count=swr_get_out_samples(s->resample,f->nb_samples);
    if(count<=0||count>96000)return -1;
    uint8_t *out=av_malloc(count*4);
    if(!out)return -1;
    int n=swr_convert(s->resample,&out,count,(const uint8_t**)f->extended_data,f->nb_samples);
    if(n>0){
        jobject data=(*e)->NewDirectByteBuffer(e,out,n*4);
        if(data){
            (*e)->CallVoidMethod(e,s->self,s->audio,ms,data);
            (*e)->DeleteLocalRef(e,data);
        }
    }
    av_free(out);
    return n<0?-1:0;
}
static int decode(Session *s,AVStream *st,AVCodecContext *c,AVFrame *f,AVPacket *p){
    if(avcodec_send_packet(c,p)<0)return 0;
    while(avcodec_receive_frame(c,f)==0){
        int64_t ts=f->best_effort_timestamp;
        int ms=ts==AV_NOPTS_VALUE?s->target:av_clip64(av_rescale_q(ts,st->time_base,(AVRational){1,1000})-s->origin,0,INT_MAX);
        int rc=0;
        if(ms>=s->target||s->thumb)
            rc=c->codec_type==AVMEDIA_TYPE_VIDEO?draw(s,f,ms):sound(s,f,ms);
        av_frame_unref(f);
        if(rc||interrupted(s))return rc?rc:-1;
    }
    return 0;
}
static int open_relay(AVFormatContext *fmt, AVIOContext **io, const char *url, int flags, AVDictionary **options){
    const char *root=fmt->opaque;
    const char *target=url;
    if(!strncmp(target,"crypto+",7)||!strncmp(target,"crypto:",7))target+=7;
    if(!root||strncmp(target,root,strlen(root))||strchr(target+strlen(root),'/'))return AVERROR(EACCES);
    return avio_open2(io,url,flags,&fmt->interrupt_callback,options);
}

JNIEXPORT jint JNICALL Java_net_orbnet_mobile_FrameDecoder_runNative(JNIEnv *e,jobject self,jobject src,jstring relay,jboolean thumb){
    Session s={.env=e,.self=self,.source=src,.thumb=thumb};
    jclass cl=(*e)->GetObjectClass(e,self);
    if(src){
        jclass sc=(*e)->GetObjectClass(e,src);
        s.read=(*e)->GetMethodID(e,sc,"readAt","(J[BII)I");
        s.length=(*e)->CallLongMethod(e,src,(*e)->GetMethodID(e,sc,"getSize","()J"));
    }
    if((*e)->ExceptionCheck(e))return -1;
    s.ready=(*e)->GetMethodID(e,cl,"ready","(IIIZ)V");
    s.control=(*e)->GetMethodID(e,cl,"control","(Z)I");
    s.stop=(*e)->GetMethodID(e,cl,"stopped","()Z");
    s.picture=(*e)->GetMethodID(e,cl,"picture","([III)V");
    s.video=(*e)->GetMethodID(e,cl,"video","(III)Landroid/view/Surface;");
    s.audio=(*e)->GetMethodID(e,cl,"audio","(ILjava/nio/ByteBuffer;)V");
    s.bytes=(*e)->NewByteArray(e,BUF);
    if((*e)->ExceptionCheck(e))return -1;
    AVFormatContext *fmt=avformat_alloc_context();
    AVCodecContext *v=NULL,*a=NULL;
    AVFrame *frame=av_frame_alloc();
    AVPacket *pkt=av_packet_alloc();
    const char *url=relay?(*e)->GetStringUTFChars(e,relay,NULL):NULL;
    char root[120];
    AVDictionary *opts=NULL;
    uint8_t *buf=src?av_malloc(BUF):NULL;
    AVIOContext *io=buf?avio_alloc_context(buf,BUF,0,&s,read_bytes,NULL,seek_bytes):NULL;
    int result=-1;
    if(!io)av_free(buf);
    if(!fmt||!frame||!pkt)goto done;
    if(relay){
        if(!url||strncmp(url,"http://127.0.0.1:",17))goto done;
        size_t n=strrchr(url,'/')-url+1;
        if(n>=sizeof(root))goto done;
        memcpy(root,url,n);root[n]=0;
        fmt->opaque=root;fmt->io_open=open_relay;
        av_dict_set(&opts,"protocol_whitelist","http,tcp,crypto",0);
        av_dict_set(&opts,"allowed_extensions","m3u8,ts,aac,mp4,m4s,vtt,mp3,m4a,key,bin",0);
        av_dict_set(&opts,"allowed_segment_extensions","ts,aac,mp4,m4s,vtt,mp3,m4a,bin",0);
        av_dict_set(&opts,"extension_picky","0",0);
        av_dict_set(&opts,"rw_timeout","15000000",0);
    }else{
        if(!io)goto done;
        fmt->pb=io;fmt->flags|=AVFMT_FLAG_CUSTOM_IO;
        av_dict_set(&opts,"protocol_whitelist","",0);
    }
    fmt->interrupt_callback=(AVIOInterruptCB){interrupted,&s};
    fmt->probesize=thumb?262144:2097152;fmt->max_analyze_duration=thumb?200000:1500000;
    fmt->max_streams=32;
    if(avformat_open_input(&fmt,url,relay?av_find_input_format("hls"):NULL,&opts)<0)goto done;
    if(!thumb||av_find_best_stream(fmt,AVMEDIA_TYPE_VIDEO,-1,-1,NULL,0)<0)avformat_find_stream_info(fmt,NULL);
    int vi=av_find_best_stream(fmt,AVMEDIA_TYPE_VIDEO,-1,-1,NULL,0);
    if(vi<0||!(v=open_codec(fmt->streams[vi],thumb)))goto done;
    int ai=thumb?-1:av_find_best_stream(fmt,AVMEDIA_TYPE_AUDIO,-1,vi,NULL,0);
    if(ai>=0&&!(a=open_codec(fmt->streams[ai],0)))ai=-1;
    s.origin=fmt->start_time==AV_NOPTS_VALUE?0:fmt->start_time/1000;
    if(!thumb)(*e)->CallVoidMethod(e,self,s.ready,v->width,v->height,
        (int)av_clip64(fmt->duration/1000,0,INT_MAX),(jboolean)(a!=NULL));
    int eof=0;
    for(uint64_t i=0;(!thumb||i<256)&&!interrupted(&s);i++){
        int target=thumb?-1:(*e)->CallIntMethod(e,self,s.control,(jboolean)eof);
        if(target==-2){result=0;break;}
        if(target>=0){
            int64_t ts=av_rescale_q(s.origin+target,(AVRational){1,1000},fmt->streams[vi]->time_base);
            int ret=av_seek_frame(fmt,vi,ts,AVSEEK_FLAG_BACKWARD);
            if(ret<0){
                // Unindexed FLV may only know keyframes already read.
                const AVIndexEntry *key=avformat_index_get_entry_from_timestamp(fmt->streams[vi],ts,AVSEEK_FLAG_BACKWARD);
                if(!key||av_seek_frame(fmt,vi,key->timestamp,AVSEEK_FLAG_BACKWARD)<0){
                    result=ret;goto done;
                }
            }
            avcodec_flush_buffers(v);
            if(a)avcodec_flush_buffers(a);
            swr_free(&s.resample);s.target=target;eof=0;
        }
        int rc=0;
        if(av_read_frame(fmt,pkt)<0){
            rc=decode(&s,fmt->streams[vi],v,frame,NULL);
            if(a&&!rc)rc=decode(&s,fmt->streams[ai],a,frame,NULL);
            eof=1;
        }else if(pkt->stream_index==vi)rc=decode(&s,fmt->streams[vi],v,frame,pkt);
        else if(a&&pkt->stream_index==ai)rc=decode(&s,fmt->streams[ai],a,frame,pkt);
        av_packet_unref(pkt);
        if(rc>0){result=1;break;}
        if(rc<0||(eof&&(thumb||!s.frames)))break;
    }
done:
    sws_freeContext(s.scale);swr_free(&s.resample);
    avcodec_free_context(&a);avcodec_free_context(&v);
    av_frame_free(&frame);av_packet_free(&pkt);
    avformat_close_input(&fmt);
    av_dict_free(&opts);
    if(url)(*e)->ReleaseStringUTFChars(e,relay,url);
    if(io)av_freep(&io->buffer);
    avio_context_free(&io);
    return result;
}
