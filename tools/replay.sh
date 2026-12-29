#!/bin/sh
# Plays the whole opening again after a change to the core (save points only fit the build they came from).
cd "$(dirname "$0")/.."; PY="${PYTHON:-python} -I"
mash() { s=$1; while [ $s -lt $2 ]; do printf ",$s:5:A"; s=$((s+$3)); done; }
SAVE=500:title NUDGE=0 SPEED=20 $PY tools/porttest.py rom/acww.nds 508 100 | grep "saved\|!!"
$PY tools/play.py title talk 1750 "10:12:128/100$(mash 200 1701 30)" 4
$PY tools/play.py talk name1 700 "10:5:A,60:5:A,340:8:146/128,390:8:30/128,440:8:70/144,490:8:173/112,540:8:98/144,620:8:220/181" 4
$PY tools/play.py name1 ride3 1200 mash:30 4
$PY tools/play.py ride3 ride4 1400 "100:5:A,150:8:START$(mash 260 1381 30)" 4
$PY tools/play.py ride4 ride5 1500 mash:30 4
$PY tools/play.py ride5 town1 1000 mash:40 4
$PY tools/play.py town1 town2 640 "20:5:A,60:5:A,100:5:A,300:90:LEFT,400:90:DOWN,500:120:RIGHT" 16
