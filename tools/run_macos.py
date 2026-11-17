#!/usr/bin/env python3
"""Run a bounded native WRC4 diagnostic; all logs/data stay under build/."""
import argparse
from datetime import datetime
import os
from pathlib import Path
import subprocess
import shutil
import sys
import time
ROOT=Path(__file__).resolve().parents[1]

def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--headless',action='store_true')
    parser.add_argument('--trace',action='store_true')
    parser.add_argument('--seconds',type=float,default=30)
    parser.add_argument('--input-script')
    parser.add_argument('--resolution',help='persist actual render resolution as WIDTHxHEIGHT[@HZ], e.g. 1920x1080@60')
    parser.add_argument('--input-command-file',type=Path,help='live test commands: sequence input[+input] hold-seconds')
    parser.add_argument('--binary',type=Path,default=ROOT/'build/macos-arm64-release/wrc4')
    parser.add_argument('--data-dir',type=Path,default=ROOT/'build/run/data',help='private settings/cache directory; use a separate directory for cold-cache tests')
    parser.add_argument('--log-file',type=Path,default=ROOT/'build/boot.log',help='native log destination; use a local temporary directory for clean pacing tests')
    parser.add_argument('--frame-times',action='store_true',help='record Present intervals in the private data directory')
    parser.add_argument('--screenshots',action='store_true')
    parser.add_argument('--screenshot-request-file',type=Path,help='capture one private backbuffer for each new integer in this file')
    parser.add_argument('--screenshot-every',type=int,default=120,help='save the first frame and every N presents')
    parser.add_argument('--screenshot-count',type=int,default=30,help='capture span in multiples of --screenshot-every')
    parser.add_argument('--sample-after',type=float,help='capture native thread stacks if still running after this many seconds')
    parser.add_argument('--game',type=Path,default=ROOT/'WRC 4')
    args=parser.parse_args()
    if args.seconds <= 0 or args.screenshot_every <= 0 or args.screenshot_count <= 0:
        parser.error('run duration and screenshot settings must be positive')
    data=args.data_dir.resolve();data.mkdir(parents=True,exist_ok=True)
    env=dict(os.environ,WRC4_DATA_DIR=str(data),WRC4_RUNTIME_DIR=str(ROOT/'build/runtime-dlls'),WRC4_WINDOWED='1')
    if args.headless:env.update(SDL_VIDEODRIVER='dummy',SDL_AUDIO_DRIVER='dummy',SDL_AUDIODRIVER='dummy')
    if args.trace:env['RECOMP_TRACE']='1'
    else:env.pop('RECOMP_TRACE',None)
    if args.input_script:env['WRC4_INPUT_SCRIPT']=args.input_script
    else:env.pop('WRC4_INPUT_SCRIPT',None)
    if args.resolution:env['WRC4_RESOLUTION']=args.resolution
    if args.input_command_file:env['WRC4_INPUT_COMMAND_FILE']=str(args.input_command_file.resolve())
    else:env.pop('WRC4_INPUT_COMMAND_FILE',None)
    if args.frame_times:env['WRC4_FRAME_TIMES']='1'
    else:env.pop('WRC4_FRAME_TIMES',None)
    if args.screenshot_request_file:env['WRC4_SCREENSHOT_REQUEST_FILE']=str(args.screenshot_request_file.resolve())
    else:env.pop('WRC4_SCREENSHOT_REQUEST_FILE',None)
    if args.screenshots:
        images=ROOT/'build/screenshots';images.mkdir(parents=True,exist_ok=True)
        env.update(WRC4_SCREENSHOT_DIR=str(images),WRC4_SCREENSHOT_EVERY=str(args.screenshot_every),WRC4_SCREENSHOT_COUNT=str(args.screenshot_count))
    else:
        for key in ('WRC4_SCREENSHOT_DIR','WRC4_SCREENSHOT_EVERY','WRC4_SCREENSHOT_COUNT','WRC4_SCREENSHOT_FROM'):
            env.pop(key,None)
    path=args.log_file.resolve();path.parent.mkdir(parents=True,exist_ok=True)
    if path.exists():
        history=path.parent/'boot-history';history.mkdir(parents=True,exist_ok=True)
        stamp=datetime.fromtimestamp(path.stat().st_mtime).strftime('%Y%m%d-%H%M%S-%f')
        shutil.copy2(path,history/f'{stamp}.log')
    with path.open('w') as log:
        proc=None;started=time.monotonic()
        try:
            proc=subprocess.Popen([str(args.binary.resolve()),'--game',str(args.game.resolve())],env=env,stdout=log,stderr=subprocess.STDOUT)
            if args.sample_after:
                try:proc.wait(timeout=min(args.sample_after,args.seconds))
                except subprocess.TimeoutExpired:
                    subprocess.run(['sample',str(proc.pid),'1','-file',str(ROOT/'build/native-threads.sample.txt')],stdout=log,stderr=subprocess.STDOUT,timeout=10)
            code=proc.wait(timeout=max(0.01,args.seconds-(time.monotonic()-started)))
        except subprocess.TimeoutExpired:code=124
        except KeyboardInterrupt:code=130
        finally:
            if proc is not None and proc.poll() is None:proc.kill();proc.wait()
    print(f'Native exit {code}; log {path}')
    lines=path.read_text(errors='replace').splitlines()
    fatal=next((i for i,line in enumerate(lines) if 'FATAL' in line or '[rt] CRASH' in line),None)
    if fatal is not None:
        print('\n'.join(lines[fatal:fatal+18]))
    else:
        print('\n'.join(lines[-35:]))
    return code if 0<=code<=255 else 128-code
if __name__=='__main__':raise SystemExit(main())
