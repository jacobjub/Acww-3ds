#!/bin/sh
# Like totown.sh, but on 15 January 2007 with snow: save points wload1 wwakeA wup1 wdown1. Needs t2 from totown.sh.
cd "$(dirname "$0")/.." && PY="${PYTHON:-python} -I"; export DATE=0701150110300000
$PY -I tools/play.py t2 wload1 700 "10:5:A,200:5:A,260:5:A,320:5:A,380:5:A,440:5:A,500:5:A,560:5:A,620:5:A" 4 | grep "saved\|!!"
$PY -I tools/play.py wload1 wwakeA 500 "10:5:A,60:5:A,120:5:A,180:5:A,240:5:A,300:5:A" 4 | grep "saved\|!!"
$PY -I tools/play.py wwakeA wup1 640 "5:5:A,60:5:A,150:5:A,250:5:A,350:5:A" 4 | grep "saved\|!!"
POKE=2341:020ba1a4:47702004 $PY -I tools/play.py wup1 wdown1 560 "5:5:A,60:5:A,200:20:RIGHT,230:100:DOWN" 8 | grep "saved\|!!"
