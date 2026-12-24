"""Перезагружает плату, отправляет строки и печатает ответы: talk.py PORT "/temp 0" "Once upon a time" """
import sys, time
import serial

s = serial.Serial(sys.argv[1], 115200, timeout=0.2)
s.dtr = False; s.rts = True; time.sleep(0.1); s.reset_input_buffer(); s.rts = False


def until_prompt(limit=45):
    buf, end = b"", time.time() + limit
    while time.time() < end and not buf.endswith(b"\n> "):
        buf += s.read(s.in_waiting or 1)
    print(buf.decode("utf-8", "replace"), flush=True)
    if not buf.endswith(b"\n> "):
        sys.exit("плата не ответила вовремя")


until_prompt()
for line in sys.argv[2:]:
    s.write(line.encode() + b"\n")
    until_prompt()
