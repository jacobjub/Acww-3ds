#!/bin/sh
# From build/town.sav to the player standing outside the house, with save points t2 load1 wakeA up1 down1 (after each core change)
cd "$(dirname "$0")/.." && PY="${PYTHON:-python} -I"
SAV=build/town.sav TAG=t2_ SAVE=500:t2 NUDGE=0 SPEED=20 $PY -I tools/porttest.py rom/acww.nds 503 110 | grep "saved\|!!"
$PY -I tools/play.py t2 load1 700 "10:5:A,200:5:A,260:5:A,320:5:A,380:5:A,440:5:A,500:5:A,560:5:A,620:5:A" 4 | grep "saved\|!!"
$PY -I tools/play.py load1 wakeA 500 "10:5:A,60:5:A,120:5:A,180:5:A,240:5:A,300:5:A" 4 | grep "saved\|!!"
$PY -I tools/play.py wakeA up1 640 "5:5:A,60:5:A,150:5:A,250:5:A,350:5:A" 4 | grep "saved\|!!"
$PY -I tools/play.py up1 down1 560 "5:5:A,60:5:A,200:20:RIGHT,230:100:DOWN" 8 | grep "saved\|!!"
