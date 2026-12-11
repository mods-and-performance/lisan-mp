#!/bin/bash
# Server-only check of vimp-bot --tour: a local server on 7799, one touring bot (with lag and loss) and one
# watching bot near it. No game. Output: tour-srv.log (server), tour-bot.log, tour-watch.log.
D=/c/Users/jorda/Documents/Codex/2026-12-03/im/vi-mp-study
R=$D/src/target/release
C=-1192,102.5,0.9
$R/vimp-server.exe --bind 127.0.0.1:7799 > $D/tour-srv.log 2>&1 &
S=$!
sleep 1
$R/vimp-bot.exe --server 127.0.0.1:7799 --names Rosa --count 1 --tour --center $C --lag 120 --loss 3 --seconds 200 > $D/tour-bot.log 2>&1 &
$R/vimp-bot.exe --server 127.0.0.1:7799 --names Watcher --count 1 --watch --center $C --radius 2 --seconds 205 > $D/tour-watch.log 2>&1
sleep 2
kill $S 2>/dev/null
echo done
