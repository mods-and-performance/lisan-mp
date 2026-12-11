#!/bin/bash
# Unattended ped/car physics lab: larp loads the save by itself (LARP_INPUT_SCRIPT), vimp.asi with weapon_lab=1
# logs, the game is closed after "lab: done" (or 6 min), then everything put back.
D=/c/Users/jorda/Documents/Codex/2026-12-03/im/vi-mp-study
I=/c/Users/jorda/AppData/Local/Programs/CNF-Larp-rx7700xt-perf-test
B=$I/bin
if tasklist | grep -qi larp.exe; then echo "close the game first"; exit 1; fi
cp $B/larp.exe.mp $B/larp.exe && cp $B/larp.pdb.mp $B/larp.pdb || exit 1
mkdir -p $I/mods && cp $D/stage/mods/* $I/mods/
printf "\nweapon_lab=1\n" >> $I/mods/vimp.ini
export LAUNCH_ENV="LARP_INPUT_SCRIPT=$(cygpath -w $B/bench-input.txt);LARP_FRAME_GENERATION=off"
powershell -NoProfile -ExecutionPolicy Bypass -File "$B/launch.ps1" > /dev/null 2>&1 &
until tasklist | grep -qi larp.exe; do sleep 2; done
echo "game running"
for i in $(seq 1 180); do
  grep -q "lab: done" $I/mods/vimp.log 2>/dev/null && { echo "lab done"; sleep 2; break; }
  tasklist | grep -qi larp.exe || { echo "game exited early"; break; }
  sleep 2
done
taskkill //IM larp.exe > /dev/null 2>&1; sleep 5; taskkill //F //IM larp.exe > /dev/null 2>&1
while tasklist | grep -qi larp.exe; do sleep 2; done
for i in 1 2 3 4 5; do cp $B/larp.exe.idle $B/larp.exe 2>/dev/null && cp $B/larp.pdb.idle $B/larp.pdb && break; sleep 3; done
cp $I/mods/vimp.log $D/vimp-wlab.log 2>/dev/null; cp $I/mods/ViceHook.log $D/vicehook-lab.log 2>/dev/null; rm -rf $I/mods
cmp $B/larp.exe $B/larp.exe.idle && echo "restored"
