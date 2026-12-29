cd "$(dirname "$0")/.."; PY="${PYTHON:-python} -I"
$PY tools/play.py t2 load1 700 "10:5:A,200:5:A,260:5:A,320:5:A,380:5:A,440:5:A,500:5:A,560:5:A,620:5:A" 1
$PY tools/play.py load1 wakeA 500 "10:5:A,60:5:A,120:5:A,180:5:A,240:5:A,300:5:A" 1
$PY tools/play.py wakeA up1 640 "5:5:A,60:5:A,150:5:A,250:5:A,350:5:A" 1
$PY tools/play.py up1 down1 560 "5:5:A,60:5:A,200:20:RIGHT,230:100:DOWN" 4
echo chain done
