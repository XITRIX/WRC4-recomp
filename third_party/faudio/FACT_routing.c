/* WRC4 local implementation of the pinned FACT cue-routing TODOs.
 * Included inside FACT.c; authored source only, no original game material.
 * Uses FACT's existing recursive apiLock and allocator/lifetime conventions. */
#include <math.h>

static uint32_t FACT_ROUTING_Channels(const FAudioVoice *voice)
{
 return voice->type == FAUDIO_VOICE_MASTER ? voice->master.inputChannels : voice->mix.inputChannels;
}
static uint32_t FACT_ROUTING_Rate(const FAudioVoice *voice)
{
 return voice->type == FAUDIO_VOICE_MASTER ? voice->master.inputSampleRate : voice->mix.inputSampleRate;
}
static void FACT_ROUTING_FreeMatrices(FACTCue *cue)
{
 FACTRoutingMatrix *m=cue->routingMatrices;
 while(m){FACTRoutingMatrix *next=m->next;cue->parentBank->parentEngine->pFree(m);m=next;}
 cue->routingMatrices=NULL;
}
void FACT_INTERNAL_ClearCueRouting(FACTCue *cue)
{
 FACT_ROUTING_FreeMatrices(cue);
 cue->parentBank->parentEngine->pFree(cue->routingSends.pSends);
 cue->routingSends.pSends=NULL;cue->routingSends.SendCount=0;cue->routingSet=false;
}
typedef uint32_t (*FACTRoutingVisitor)(FACTCue*,FACTWave*,void*);
static uint32_t FACT_ROUTING_Visit(FACTCue *cue,FACTRoutingVisitor visit,void *data)
{
 uint32_t i,rc;
 if(cue->simpleWave){rc=visit(cue,cue->simpleWave,data);if(rc)return rc;}
 if(cue->playingSound)for(i=0;i<cue->playingSound->sound->trackCount;++i){
  FACTTrackInstance *track=&cue->playingSound->tracks[i];
  if(track->activeWave.wave){rc=visit(cue,track->activeWave.wave,data);if(rc)return rc;}
  if(track->upcomingWave.wave&&track->upcomingWave.wave!=track->activeWave.wave){rc=visit(cue,track->upcomingWave.wave,data);if(rc)return rc;}
 }
 return FAUDIO_OK;
}
static uint32_t FACT_ROUTING_CheckSends(FACTCue *cue,const FAudioVoiceSends *sends)
{
 uint32_t i,j,rate=0;
 if(!sends||sends->SendCount>64||(sends->SendCount&&!sends->pSends))return FAUDIO_E_INVALID_CALL;
 for(i=0;i<sends->SendCount;++i){FAudioVoice *v=sends->pSends[i].pOutputVoice;
  if(!v||v->type==FAUDIO_VOICE_SOURCE||v->audio!=cue->parentBank->parentEngine->audio||
   sends->pSends[i].Flags&~FAUDIO_SEND_USEFILTER)return FAUDIO_E_INVALID_CALL;
  if(FACT_ROUTING_Channels(v)<1||FACT_ROUTING_Channels(v)>8)return FAUDIO_E_INVALID_CALL;
  if(i&&rate!=FACT_ROUTING_Rate(v))return FAUDIO_E_INVALID_CALL;rate=FACT_ROUTING_Rate(v);
  for(j=0;j<i;++j)if(v==sends->pSends[j].pOutputVoice)return FAUDIO_E_INVALID_CALL;
 }
 return FAUDIO_OK;
}
static uint32_t FACT_ROUTING_SetWaveSends(FACTCue *cue,FACTWave *wave,void *data)
{
 uint32_t rc;
 if(!wave->voice||wave->voice->audio!=cue->parentBank->parentEngine->audio)return FAUDIO_E_INVALID_CALL;
 rc=FAudioVoice_SetOutputVoices(wave->voice,(const FAudioVoiceSends*)data);if(!rc)wave->routingApplied=true;return rc;
}
static uint32_t FACT_ROUTING_CheckWave(FACTCue *cue,FACTWave *wave,void *unused)
{
 (void)unused;return !wave->voice||wave->voice->audio!=cue->parentBank->parentEngine->audio?FAUDIO_E_INVALID_CALL:FAUDIO_OK;
}
static int FACT_ROUTING_Attached(const FAudioVoiceSends *sends,const FAudioVoice *target)
{
 uint32_t i;for(i=0;i<sends->SendCount;++i)if(sends->pSends[i].pOutputVoice==target)return 1;return 0;
}
static uint32_t FACT_ROUTING_CheckMatrix(FACTCue *cue,FACTWave *wave,void *data)
{
 FACTRoutingMatrix *m=(FACTRoutingMatrix*)data;
 if(FACT_ROUTING_CheckWave(cue,wave,NULL)||wave->voice->outputChannels!=m->sourceChannels||
  !FACT_ROUTING_Attached(&wave->voice->sends,m->destination))return FAUDIO_E_INVALID_CALL;
 return FAUDIO_OK;
}
static uint32_t FACT_ROUTING_SetWaveMatrix(FACTCue *cue,FACTWave *wave,void *data)
{
 FACTRoutingMatrix *m=(FACTRoutingMatrix*)data;uint32_t rc;(void)cue;
 rc=FAudioVoice_SetOutputMatrix(wave->voice,m->destination,m->sourceChannels,m->destinationChannels,m->coefficients,FAUDIO_COMMIT_NOW);if(!rc)wave->routingApplied=true;return rc;
}
static int FACT_ROUTING_SameSends(const FAudioVoiceSends *a,const FAudioVoiceSends *b)
{
 uint32_t i;if(a->SendCount!=b->SendCount)return 0;
 for(i=0;i<a->SendCount;++i)if(a->pSends[i].Flags!=b->pSends[i].Flags||a->pSends[i].pOutputVoice!=b->pSends[i].pOutputVoice)return 0;return 1;
}
uint32_t FACT_INTERNAL_ApplyCueRouting(FACTCue *cue,FACTWave *wave)
{
 FACTRoutingMatrix *m;uint32_t rc;int reroute;
 if(FACT_ROUTING_CheckWave(cue,wave,NULL))return FAUDIO_E_INVALID_CALL;
 /* Validate all stored matrices before altering this new source's route. */
 for(m=cue->routingMatrices;m;m=m->next){const FAudioVoiceSends *s=cue->routingSet?&cue->routingSends:&wave->voice->sends;
  if(wave->voice->outputChannels!=m->sourceChannels||!FACT_ROUTING_Attached(s,m->destination))return FAUDIO_E_INVALID_CALL;
 }
 reroute=cue->routingSet&&!FACT_ROUTING_SameSends(&cue->routingSends,&wave->voice->sends);
 /* Play/resume must preserve live per-wave spatial matrix updates. Public
  * setters already applied their changes to existing waves; only initialize
  * a new wave or repair a route changed by internal authored DSP setup. */
 if(wave->routingApplied&&!reroute)return FAUDIO_OK;
 if(reroute){rc=FAudioVoice_SetOutputVoices(wave->voice,&cue->routingSends);if(rc)return rc;}
 if(cue->active3D&&wave->voice->sends.SendCount){
  if(FACT_ROUTING_Channels(wave->voice->sends.pSends[0].pOutputVoice)!=cue->dstChannels)return FAUDIO_E_INVALID_CALL;
  rc=FACTWave_SetMatrixCoefficients(wave,cue->srcChannels,cue->dstChannels,cue->matrixCoefficients);if(rc)return rc;
 }
 for(m=cue->routingMatrices;m;m=m->next){rc=FACT_ROUTING_SetWaveMatrix(cue,wave,m);if(rc)return rc;}
 wave->routingApplied=true;
 return FAUDIO_OK;
}
uint32_t FACTCue_SetOutputVoices(FACTCue *cue,const FAudioVoiceSends *list)
{
 FACTAudioEngine *engine;FAudioVoiceSends next;FAudioSendDescriptor defaultSend;uint32_t rc;
 if(!cue)return FAUDIO_E_INVALID_CALL;engine=cue->parentBank->parentEngine;
 defaultSend.Flags=0;defaultSend.pOutputVoice=engine->master;next.SendCount=1;next.pSends=&defaultSend;
 if(list)next=*list;
 FAudio_PlatformLockMutex(engine->apiLock);
 rc=FACT_ROUTING_CheckSends(cue,&next);if(rc)goto done;
 rc=FACT_ROUTING_Visit(cue,FACT_ROUTING_CheckWave,NULL);if(rc)goto done;
 if(next.SendCount){FAudioSendDescriptor *copy=(FAudioSendDescriptor*)engine->pMalloc(sizeof(*copy)*next.SendCount);
  if(!copy){rc=FAUDIO_E_OUT_OF_MEMORY;goto done;}FAudio_memcpy(copy,next.pSends,sizeof(*copy)*next.SendCount);next.pSends=copy;
 }else next.pSends=NULL;
 rc=FACT_ROUTING_Visit(cue,FACT_ROUTING_SetWaveSends,&next);
 if(rc){engine->pFree(next.pSends);goto done;}
 engine->pFree(cue->routingSends.pSends);cue->routingSends=next;cue->routingSet=true;
 /* XAudio resets send matrices when the send list changes. */
 FACT_ROUTING_FreeMatrices(cue);
done:FAudio_PlatformUnlockMutex(engine->apiLock);return rc;
}
uint32_t FACTCue_SetOutputVoiceMatrix(FACTCue *cue,const FAudioVoice *destination,uint32_t sourceChannels,uint32_t destinationChannels,const float *values)
{
 FACTAudioEngine *engine;FACTRoutingMatrix *next,**slot;uint32_t i,rc=FAUDIO_OK;FAudioVoiceSends defaults;FAudioSendDescriptor d;
 if(!cue||!values||!sourceChannels||sourceChannels>8||!destinationChannels||destinationChannels>8)return FAUDIO_E_INVALID_CALL;
 engine=cue->parentBank->parentEngine;FAudio_PlatformLockMutex(engine->apiLock);
 d.Flags=0;d.pOutputVoice=engine->master;defaults.SendCount=1;defaults.pSends=&d;
 const FAudioVoiceSends *sends=cue->routingSet?&cue->routingSends:cue->simpleWave?&cue->simpleWave->voice->sends:&defaults;
 if(!destination){if(sends->SendCount!=1){rc=FAUDIO_E_INVALID_CALL;goto done;}destination=sends->pSends[0].pOutputVoice;}
 if(!destination||destination->audio!=engine->audio||destination->type==FAUDIO_VOICE_SOURCE||
  !FACT_ROUTING_Attached(sends,destination)||FACT_ROUTING_Channels(destination)!=destinationChannels){rc=FAUDIO_E_INVALID_CALL;goto done;}
 for(i=0;i<sourceChannels*destinationChannels;++i)if(!isfinite(values[i])||fabsf(values[i])>FAUDIO_MAX_VOLUME_LEVEL){rc=FAUDIO_E_INVALID_CALL;goto done;}
 next=(FACTRoutingMatrix*)engine->pMalloc(sizeof(*next)+sizeof(float)*sourceChannels*destinationChannels);
 if(!next){rc=FAUDIO_E_OUT_OF_MEMORY;goto done;}
 next->destination=(FAudioVoice*)destination;next->sourceChannels=sourceChannels;next->destinationChannels=destinationChannels;next->coefficients=(float*)(next+1);
 FAudio_memcpy(next->coefficients,values,sizeof(float)*sourceChannels*destinationChannels);
 rc=FACT_ROUTING_Visit(cue,FACT_ROUTING_CheckMatrix,next);
 if(!rc)rc=FACT_ROUTING_Visit(cue,FACT_ROUTING_SetWaveMatrix,next);
 if(rc){engine->pFree(next);goto done;}
 slot=&cue->routingMatrices;while(*slot&&(*slot)->destination!=destination)slot=&(*slot)->next;
 if(*slot){FACTRoutingMatrix *old=*slot;next->next=old->next;*slot=next;engine->pFree(old);}else{next->next=NULL;*slot=next;}
done:FAudio_PlatformUnlockMutex(engine->apiLock);return rc;
}
