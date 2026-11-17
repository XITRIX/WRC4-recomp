#!/usr/bin/env python3
"""Apply the local cue-routing implementation to exactly the pinned FAudio."""
from pathlib import Path
import shutil
import sys
root=Path(__file__).resolve().parent
source=Path(sys.argv[1])/'src'

def edit(name,old,new):
    p=source/name;text=p.read_text()
    if new in text:return
    if text.count(old)!=1:raise SystemExit(f'Pinned FAudio routing seam mismatch: {name}: {old[:70]!r}')
    p.write_text(text.replace(old,new,1))

edit('FACT_internal.h','struct FACTCue\n{', '''/* WRC4: persistent public cue sends/matrices (not guest/private patches). */
typedef struct FACTRoutingMatrix {
 struct FACTRoutingMatrix *next;
 FAudioVoice *destination;
 uint32_t sourceChannels, destinationChannels;
 float *coefficients;
} FACTRoutingMatrix;
struct FACTCue
{''')
edit('FACT_internal.h','\t/* 3D Data */\n\tbool active3D;', '''\t/* WRC4: output settings survive delayed/looped wave creation. */
 bool routingSet;
 FAudioVoiceSends routingSends;
 FACTRoutingMatrix *routingMatrices;
\t/* 3D Data */
\tbool active3D;''')
edit('FACT_internal.h','/* Internal functions */','''/* WRC4 cue routing; called with the existing FACT API lock held. */
uint32_t FACT_INTERNAL_ApplyCueRouting(FACTCue *cue, FACTWave *wave);
void FACT_INTERNAL_ClearCueRouting(FACTCue *cue);
/* Internal functions */''')
edit('FACT_internal.h','\t/* FAudio references */\n\tuint16_t srcChannels;', '''\t/* WRC4: don't reset live per-wave matrices on subsequent Play. */
 bool routingApplied;
\t/* FAudio references */
\tuint16_t srcChannels;''')
edit('FACT.c','\t(*ppWave)->state = FACT_STATE_PREPARED;', '''\t(*ppWave)->routingApplied = false; /* WRC4 */
\t(*ppWave)->state = FACT_STATE_PREPARED;''')
edit('FACT.c','\tpCue->parentBank->parentEngine->pFree(pCue->variableValues);','''\tFACT_INTERNAL_ClearCueRouting(pCue); /* WRC4 */
\tpCue->parentBank->parentEngine->pFree(pCue->variableValues);''')
p=source/'FACT.c';text=p.read_text();marker='#include "FACT_routing.c" /* WRC4: implement public cue routing */'
if marker not in text:
    start=text.index('uint32_t FACTCue_SetOutputVoices(')
    end=text.index('/* vim:',start)
    expected=text[start:end]
    if expected.count('/* TODO */')!=2 or expected.count('return FAUDIO_OK;')!=2:raise SystemExit('Pinned FAudio cue TODOs changed')
    p.write_text(text[:start]+marker+'\n\n'+text[end:])
edit('FACT_internal.c','\tif (evt->wave.variationFlags & VARIATION_FLAG_PITCH)', '''\t/* WRC4: preserve public routing for every new/loop/variation wave. */
 if (FACT_INTERNAL_ApplyCueRouting(cue, trackInst->upcomingWave.wave) != FAUDIO_OK)
  FAudio_Log("FACT: failed applying cue output routing to upcoming wave\\n");
\tif (evt->wave.variationFlags & VARIATION_FLAG_PITCH)''')
edit('FACT_internal.c','\t\t\tcue->simpleWave->parentCue = cue;', '''\t\t\tcue->simpleWave->parentCue = cue;
   if (FACT_INTERNAL_ApplyCueRouting(cue, cue->simpleWave) != FAUDIO_OK)
    FAudio_Log("FACT: failed applying cue output routing to simple wave\\n");''')
# Play's legacy 3D matrix can override a custom per-destination matrix; reapply
# stored public output matrices after that legacy setup, before Play starts.
edit('FACT.c','\t\tFACTWave_Play(pCue->simpleWave);','''\t\tuint32_t routingResult = FACT_INTERNAL_ApplyCueRouting(pCue, pCue->simpleWave);
  if (routingResult != FAUDIO_OK) { FAudio_PlatformUnlockMutex(pCue->parentBank->parentEngine->apiLock); return routingResult; }
\t\tFACTWave_Play(pCue->simpleWave);''')
edit('FACT.c','\tif (!(pWave->state & FACT_STATE_PAUSED))\n\t{',''' /* WRC4: report unsupported future-format routing before starting output. */
 if (pWave->parentCue) {
  uint32_t routingResult = FACT_INTERNAL_ApplyCueRouting(pWave->parentCue, pWave);
  if (routingResult != FAUDIO_OK) { FAudio_PlatformUnlockMutex(pWave->parentBank->parentEngine->apiLock); return routingResult; }
 }
\tif (!(pWave->state & FACT_STATE_PAUSED))
\t{''')
shutil.copyfile(root/'FACT_routing.c',source/'FACT_routing.c')
