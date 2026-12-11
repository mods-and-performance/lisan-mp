#!/bin/bash
# World-entry crash lab, 10 minutes at most: the mods-host build (larp.exe.mp) started again and again, with the mods
# (ViceHook + vimp, a local server) and without (no mods folder), in turn. larp loads the save by itself
# (LARP_INPUT_SCRIPT); a run ends 30 s into the world, at a crash, or at 110 s. Results: crashlab.log.
# Everything put back at the end (bin\larp.exe = idle build, no mods folder).
D=/c/Users/jorda/Documents/Codex/2026-12-03/im/vi-mp-study
I=/c/Users/jorda/AppData/Local/Programs/CNF-Larp-rx7700xt-perf-test
B=$I/bin
SNAP=/c/Users/jorda/Documents/Codex/2026-12-03/im/larp-watch/snapshots
LOG=$D/crashlab.log
LIMIT=${LIMIT:-600}
if tasklist | grep -qi larp.exe; then echo "close the game first"; exit 1; fi
mkdir -p $SNAP
start=$(date +%s)
echo "crash lab $(date +%H:%M:%S), ${LIMIT} s at most" | tee $LOG
cp $B/larp.exe.mp $B/larp.exe && cp $B/larp.pdb.mp $B/larp.pdb || exit 1
export LAUNCH_ENV="LARP_INPUT_SCRIPT=$(cygpath -w $B/bench-input.txt)"
n=0
while :; do
  now=$(date +%s)
  [ $((now - start + 125)) -gt $LIMIT ] && break  # a run takes up to ~120 s: none starts that would end past the limit
  n=$((n + 1))
  if [ $((n % 2)) -eq 1 ]; then mode=mods; else mode=none; fi
  rm -rf $I/mods
  if [ $mode = mods ]; then
    mkdir -p $I/mods && cp $D/stage/mods/* $I/mods/
    $D/src/target/release/vimp-server.exe --bind 127.0.0.1:7788 > /dev/null 2>&1 &
  fi
  rm -f $I/logs/play.log  # no line of the last run read as this one's
  t0=$(date +%s)
  powershell -NoProfile -ExecutionPolicy Bypass -File "$B/launch.ps1" > /dev/null 2>&1 &
  until tasklist | grep -qi larp.exe; do sleep 1; done
  result=timeout; inworld=0
  while :; do
    sleep 2
    el=$(( $(date +%s) - t0 ))
    if grep -aq "host GPU failure" $I/logs/play.log 2>/dev/null; then result=CRASH; break; fi
    if ! tasklist | grep -qi larp.exe; then result=exited; break; fi
    if [ $inworld -eq 0 ] && grep -aq "draws into the texture the title presents" $I/logs/play.log 2>/dev/null; then inworld=$el; fi
    if [ $inworld -gt 0 ] && [ $((el - inworld)) -ge 30 ]; then result=ok; break; fi
    [ $el -ge 110 ] && break
  done
  el=$(( $(date +%s) - t0 ))
  taskkill //IM larp.exe > /dev/null 2>&1; sleep 4; taskkill //F //IM larp.exe > /dev/null 2>&1
  taskkill //F //IM vimp-server.exe > /dev/null 2>&1
  while tasklist | grep -qi larp.exe; do sleep 1; done
  sleep 2
  if [ $result = CRASH ] || [ $result = exited ]; then cp $I/logs/play.log $SNAP/play-crashlab-$n-$mode.log 2>/dev/null; fi
  echo "run $n ($mode): $result after ${el} s (in world at ${inworld} s)" | tee -a $LOG
done
for i in 1 2 3 4 5; do cp $B/larp.exe.idle $B/larp.exe 2>/dev/null && cp $B/larp.pdb.idle $B/larp.pdb && break; sleep 3; done
rm -rf $I/mods
cmp $B/larp.exe $B/larp.exe.idle && echo "restored" | tee -a $LOG
echo "done $(date +%H:%M:%S), $(( $(date +%s) - start )) s" | tee -a $LOG
