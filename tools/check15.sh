# check15.sh: build 15's points, six runs at the same time from down1 (town.sav). About a minute.
cd "$(dirname "$0")/.."; PY="${PYTHON:-python} -I"; P=$((0x2386790)); h(){ printf %x $1; }
at(){ x=$(h $1); z=$(h $2); k=""; for f in 2902 2903 2904; do k="$k,$f:$(h $((P+0x5c))):$x,$f:$(h $((P+0x64))):$z,$f:$(h $((P+0x68))):$x,$f:$(h $((P+0x70))):$z"; done; echo ${k#,}; }
( POKE=$(at 421888 521000) CRACKS=1 $PY tools/play.py down1 an1 170 "20:14:UP,50:5:A" 2 ) >build/q1.txt 2>&1 </dev/null &
( POKE=$(at 495616 332584) CRACKS=1 $PY tools/play.py down1 an2 170 "20:14:UP,50:5:A" 2 ) >build/q2.txt 2>&1 </dev/null &
( $PY tools/play.py down1 lab 100 "8:6:115/74,55:6:147/41" 4 ) >build/q4.txt 2>&1 </dev/null &
( POKE=$(at 372736 610304) $PY tools/play.py down1 pk 120 "24:5:B" 12 ) >build/q5.txt 2>&1 </dev/null &
( WN=400 WATCH=$(h $((P+0x5c)))-$(h $((P+0x5f))) LOAD=down1 TAG=sp_ NUDGE=0 SPEED=20 INPUT="2905:80:RIGHT,2905:80:B" timeout 80 $PY tools/porttest.py rom/acww.nds 2985 90 ) >build/q6.txt 2>&1 </dev/null &
wait; cat build/q?.txt | grep "saved\|!!\|Error" | head
for f in an1 an2; do echo "$f pictures: $(grep -c cracks build/play_$f.txt) with gaps: $(grep cracks build/play_$f.txt | grep -v cut | grep -vc 'px 0 >3px')"; grep cracks build/play_$f.txt | grep -v cut | sed 's/.*worst \([0-9.]*\).*/\1/' | sort -n | tail -1; done
echo run: ; grep "^watch frame" build/q6.txt | awk '{print $3, strtonum("0x" $8)}' | uniq | awk 'NR%4==0' | tail -14 | tr '\n' ';'
