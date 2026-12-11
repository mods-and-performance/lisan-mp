#!/bin/bash
# In-game VI-MP test: local server + 2 bots, the mods-host larp build and VI-MP's mods for one run;
# everything put back when the game exits (bin\larp.exe = idle build, no mods folder).
D=/c/Users/jorda/Documents/Codex/2026-12-03/im/vi-mp-study
I=/c/Users/jorda/AppData/Local/Programs/CNF-Larp-rx7700xt-perf-test
B=$I/bin
if tasklist | grep -qi larp.exe; then echo "close the game first"; exit 1; fi
cp $B/larp.exe.mp $B/larp.exe && cp $B/larp.pdb.mp $B/larp.pdb || exit 1
mkdir -p $I/mods && cp $D/stage/mods/* $I/mods/
echo "crew=bot" >> $I/mods/vimp.ini
echo "trace=VI_GIVE_ITEM_TO_PED_ASYNC" >> $I/mods/vimp.ini
$D/src/target/release/vimp-server.exe --bind 127.0.0.1:7788 > $D/server-ingame.log 2>&1 &
sleep 1
$D/src/target/release/vimp-bot.exe --server 127.0.0.1:7788 --count 2 --crew > $D/bot-ingame.log 2>&1 &
unset LAUNCH_ENV
powershell -NoProfile -ExecutionPolicy Bypass -File "$B/launch.ps1" > /dev/null 2>&1 &
until tasklist | grep -qi larp.exe; do sleep 2; done
echo "game running"
while tasklist | grep -qi larp.exe; do sleep 5; done
taskkill //F //IM vimp-bot.exe > /dev/null 2>&1; taskkill //F //IM vimp-server.exe > /dev/null 2>&1
for i in 1 2 3 4 5; do cp $B/larp.exe.idle $B/larp.exe 2>/dev/null && cp $B/larp.pdb.idle $B/larp.pdb && break; sleep 3; done
cp $I/mods/vimp.log $D/vimp-ingame.log 2>/dev/null; cp $I/mods/ViceTrace.log $D/ViceTrace-ingame.log 2>/dev/null; cp $I/mods/ViceHook.log $D/ViceHook-ingame.log 2>/dev/null; rm -rf $I/mods
cmp $B/larp.exe $B/larp.exe.idle && echo "restored"
