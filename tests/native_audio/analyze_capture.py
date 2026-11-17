#!/usr/bin/env python3
"""Inspect raw-float diagnostic WAV levels; never play audio or change volume."""
import argparse
import array
import json
import math
from pathlib import Path
import struct
import sys
import wave

def analyze(path, quiet=False):
    data=path.read_bytes()
    if data[:4]!=b'RIFF' or data[8:12]!=b'WAVE':raise ValueError('Expected RIFF/WAVE capture')
    if len(data)<12:raise ValueError('Truncated capture header')
    committed=struct.unpack_from('<I',data,4)[0]+8
    if committed>len(data):raise ValueError('Truncated capture; wait for its next checkpoint')
    # A live writer may have appended PCM beyond its last committed header.
    # Analyze that complete checkpoint rather than interpreting PCM as chunks.
    data=data[:committed]
    fmt=None;pcm=None;at=12
    while at+8<=len(data):
        name,size=struct.unpack_from('<4sI',data,at);at+=8
        if at+size>len(data):raise ValueError('Truncated capture chunk; wait for its next checkpoint')
        if name==b'fmt ':fmt=struct.unpack_from('<HHIIHH',data,at)
        elif name==b'data':pcm=data[at:at+size]
        at+=size+(size&1)
    if not fmt or pcm is None:raise ValueError('Missing format or data')
    tag,channels,rate,byte_rate,align,bits=fmt
    if tag!=3 or bits!=32 or channels<1 or align!=channels*4 or byte_rate!=rate*align or len(pcm)%align:raise ValueError('Expected whole interleaved float32 frames')
    samples=array.array('f');samples.frombytes(pcm)
    if sys.byteorder!='little':samples.byteswap()
    count=len(samples);nonfinite=0;clipped=0;peak=energy=total=0.0
    for v in samples:
        if not math.isfinite(v):nonfinite+=1;continue
        peak=max(peak,abs(v));energy+=v*v;total+=v;clipped+=abs(v)>1
    finite=count-nonfinite;rms=math.sqrt(energy/finite) if finite else 0
    result=dict(source=str(path),channels=channels,rate=rate,frames=count//channels,duration_s=count/channels/rate,
                peak=peak,rms=rms,peak_dbfs=20*math.log10(peak) if peak else None,
                rms_dbfs=20*math.log10(rms) if rms else None,dc_mean=total/finite if finite else 0,
                nonfinite=nonfinite,over_one=clipped,over_one_fraction=clipped/count if count else 0)
    if quiet:
        # Artifact-only normalization: <=-20dBFS peak and <=-30dBFS RMS.
        # It does not change native audio or claim to fix the original gain.
        gain=min(.1/peak if peak else 1,10**(-30/20)/rms if rms else 1,1)
        preview=path.with_name(path.stem+'-quiet.wav');integer=array.array('h')
        integer.extend(round(max(-1,min(1,v*gain))*32767) if math.isfinite(v) else 0 for v in samples)
        if sys.byteorder!='little':integer.byteswap()
        with wave.open(str(preview),'wb') as out:out.setnchannels(channels);out.setsampwidth(2);out.setframerate(rate);out.writeframes(integer.tobytes())
        result.update(quiet_preview=str(preview),preview_gain=gain)
    return result

if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__);parser.add_argument('capture',type=Path);parser.add_argument('--quiet-preview',action='store_true')
    args=parser.parse_args()
    try:print(json.dumps(analyze(args.capture,args.quiet_preview),indent=2))
    except (OSError,ValueError,struct.error) as error:parser.exit(1,f'{error}\n')
