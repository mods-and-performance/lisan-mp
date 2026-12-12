#!/bin/bash
# In-game tour test: local server + Rosa (vimp-bot --tour: walks, shoots, dies, drives, leaves, drops, comes back), the mods-host larp build and VI-MP's mods for one run;
# everything put back when the game exits (bin\larp.exe = idle build, no mods folder).
D=/c/Users/jorda/Documents/Codex/2026-12-03/im/vi-mp-study
I=/c/Users/jorda/AppData/Local/Programs/CNF-Larp-rx7700xt-perf-test
B=$I/bin
if tasklist | grep -qi larp.exe; then echo "close the game first"; exit 1; fi
cp $B/larp.exe.mp $B/larp.exe && cp $B/larp.pdb.mp $B/larp.pdb || exit 1
mkdir -p $I/mods && cp $D/stage/mods/* $I/mods/
$D/src/target/release/vimp-server.exe --bind 127.0.0.1:7788 > $D/server-ingame.log 2>&1 &
sleep 1
# ROSA_LATER=1: no Rosa yet (start her by hand once the player stands outside: she tours where she first sees them).
[ -z "$ROSA_LATER" ] && $D/src/target/release/vimp-bot.exe --server 127.0.0.1:7788 --names Rosa --count 1 ${ROSA_DOES:---tour} --lag 120 --loss 3 > $D/bot-ingame.log 2>&1 &
# TOUR_FG_OFF=1: no frame generation (its start at the world entry took the card down twice in a row, 2026-12-11).
if [ -n "$TOUR_FG_OFF" ]; then export LAUNCH_ENV="LARP_FRAME_GENERATION=off"; else unset LAUNCH_ENV; fi
# TOUR_DRED=1: the card's crash recorder on (LARP_D3D12_DRED=1, options.ini gpu_debug): 0 of 15 world-entry hangs
# with it on 12-10, about 5 fps less.
if [ -n "$TOUR_DRED" ]; then export LAUNCH_ENV="${LAUNCH_ENV:+$LAUNCH_ENV;}LARP_D3D12_DRED=1"; fi
powershell -NoProfile -ExecutionPolicy Bypass -File "$B/launch.ps1" > /dev/null 2>&1 &
# Freezes and crashes leave a snapshot (larp-watch/snapshots).
# Detached: a background job of this script was killed with it, before it noted the game's end.
powershell -NoProfile -Command "Start-Process powershell -WindowStyle Hidden -ArgumentList '-NoProfile','-ExecutionPolicy','Bypass','-File','C:\Users\jorda\Documents\Codex\2026-12-03\im\larp-watch\larp-watch.ps1'"
until tasklist | grep -qi larp.exe; do sleep 2; done
echo "game running"
while tasklist | grep -qi larp.exe; do sleep 5; done
taskkill //F //IM vimp-bot.exe > /dev/null 2>&1; taskkill //F //IM vimp-server.exe > /dev/null 2>&1
for i in 1 2 3 4 5; do cp $B/larp.exe.idle $B/larp.exe 2>/dev/null && cp $B/larp.pdb.idle $B/larp.pdb && break; sleep 3; done
cp $I/mods/vimp.log $D/vimp-ingame.log 2>/dev/null; rm -rf $I/mods
# The game's own log, whatever happened (it is written anew at the next launch).
mkdir -p /c/Users/jorda/Documents/Codex/2026-12-03/im/larp-watch/snapshots && cp $I/logs/play.log /c/Users/jorda/Documents/Codex/2026-12-03/im/larp-watch/snapshots/play-tour-$(date +%Y%m%d-%H%M%S).log 2>/dev/null
cmp $B/larp.exe $B/larp.exe.idle && echo "restored"
