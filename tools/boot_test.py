"""Много раз перезагружает плату и ищет зацикленный вывод: boot_test.py PORT N"""
import re, sys, time
import serial

s = serial.Serial(sys.argv[1], 115200, timeout=0.1)
s.dtr = False
bad = 0
for i in range(int(sys.argv[2])):
    s.rts = True; time.sleep(0.15); s.reset_input_buffer(); s.rts = False
    buf, end = b"", time.time() + 2.8
    while time.time() < end:
        buf += s.read(s.in_waiting or 1)
    t = buf.decode("utf-8", "replace")
    story = t.partition("free heap")[2].partition("\n")[2]
    loop = re.search(r"(\S+)( \1){4}", story)
    broken = bool(loop) or "Once upon a time" not in story
    bad += broken
    print(i, "BAD" if broken else "ok", repr((t if broken else story)[-160:] if broken else story[16:75]), flush=True)
print("сбоев:", bad)
