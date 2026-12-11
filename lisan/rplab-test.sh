#!/bin/bash
# Unattended ped/car physics lab: larp loads the save by itself (LARP_INPUT_SCRIPT), vimp.asi with ped_lab=1
# logs, the game is closed after "lab: done" (or 6 min), then everything put back.
D=/c/Users/jorda/Documents/Codex/2026-12-03/im/vi-mp-study
I=/c/Users/jorda/AppData/Local/Programs/CNF-Larp-rx7700xt-perf-test
B=$I/bin
if tasklist | grep -qi larp.exe; then echo "close the game first"; exit 1; fi
cp $B/larp.exe.mp $B/larp.exe && cp $B/larp.pdb.mp $B/larp.pdb || exit 1
mkdir -p $I/mods && cp $D/stage/mods/* $I/mods/
[ -n "$EXTRA_INI" ] && echo "$EXTRA_INI" >> $I/mods/vimp.ini
$D/src/target/release/vimp-server.exe --bind 127.0.0.1:7788 > $D/server-lab.log 2>&1 &
sleep 1
$D/src/target/release/vimp-bot.exe --server 127.0.0.1:7788 --replay $(cygpath -w $D/vimp-rec-building.csv) > $D/bot-lab.log 2>&1 &
export LAUNCH_ENV="LARP_INPUT_SCRIPT=$(cygpath -w $B/bench-input.txt);LARP_FRAME_GENERATION=off"
powershell -NoProfile -ExecutionPolicy Bypass -File "$B/launch.ps1" > /dev/null 2>&1 &
until tasklist | grep -qi larp.exe; do sleep 2; done
echo "game running"
for i in $(seq 1 180); do
  [ "$(grep -c "diag: player 1 model" $I/mods/vimp.log 2>/dev/null)" -ge 30 ] 2>/dev/null && { echo "lab done"; sleep 2; break; }
  tasklist | grep -qi larp.exe || { echo "game exited early"; break; }
  sleep 2
done
taskkill //IM larp.exe > /dev/null 2>&1; taskkill //F //IM vimp-bot.exe > /dev/null 2>&1; taskkill //F //IM vimp-server.exe > /dev/null 2>&1; sleep 5; taskkill //F //IM larp.exe > /dev/null 2>&1
while tasklist | grep -qi larp.exe; do sleep 2; done
for i in 1 2 3 4 5; do cp $B/larp.exe.idle $B/larp.exe 2>/dev/null && cp $B/larp.pdb.idle $B/larp.pdb && break; sleep 3; done
cp $I/mods/vimp.log $D/vimp-rplab-$TAG.log 2>/dev/null; cp $I/mods/ViceHook.log $D/vicehook-lab.log 2>/dev/null; rm -rf $I/mods
cmp $B/larp.exe $B/larp.exe.idle && echo "restored"
