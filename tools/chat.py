"""Чат с моделью на ESP32: uv run --with pyserial python tools/chat.py [порт] [-c "текст" ...]"""
import argparse, codecs, glob, sys, time


def checksum(seq, text):
    h = 7 * 31 + seq
    for b in text:
        h = (h * 31 + b) & 0xFFFF
    return h


class Frames:
    """Собирает кадры платы, отбрасывая повторы и мусор."""
    def __init__(self):
        self.buf, self.next, self.dropped, self.lost = b"", None, 0, 0

    def feed(self, data):
        self.buf += data
        while (end := self.buf.find(b"\x03")) >= 0:
            raw, self.buf = self.buf[:end], self.buf[end + 1:]
            raw = raw[raw.rfind(b"\x02") + 1:] if b"\x02" in raw else b""
            try:
                seq, total = int(raw[:2], 16), int(raw[2:6], 16)
            except ValueError:
                self.dropped += 1
                continue
            text = raw[6:]
            ahead = 0 if self.next is None else (seq - self.next) & 255
            if checksum(seq, text) != total or ahead >= 128:
                self.dropped += 1
                continue
            self.lost += ahead
            self.next = (seq + 1) & 255
            yield text
        if len(self.buf) > 4096:  # бесконечный повтор без конца кадра
            i = self.buf.rfind(b"\x02")
            self.buf = self.buf[i:] if i >= 0 and len(self.buf) - i < 64 else b""


def main():
    import serial
    ap = argparse.ArgumentParser()
    ap.add_argument("port", nargs="?")
    ap.add_argument("-c", action="append", help="отправить строку и выйти (можно несколько)")
    a = ap.parse_args()
    ports = [a.port] if a.port else glob.glob("/dev/cu.usbserial*") + glob.glob("/dev/cu.SLAB*")
    if not ports:
        sys.exit("ESP32 не найдена: проверьте кабель")
    s = serial.Serial()
    s.port, s.baudrate, s.timeout, s.exclusive = ports[0], 115200, 0.05, True
    s.dtr = s.rts = False
    try:
        s.open()
    except serial.SerialException as e:
        sys.exit(f"Порт занят или недоступен (закройте другой монитор): {e}")
    fr = Frames()

    def wait(show, limit, hello=False):
        dec, end, ping = codecs.getincrementaldecoder("utf-8")("replace"), time.time() + limit, 0
        while time.time() < end:
            if hello and time.time() > ping:
                s.write(b"\x10")
                ping = time.time() + 1
            for t in fr.feed(s.read(min(s.in_waiting, 4096) or 1)):
                if t == b"\x04":
                    return True
                end = time.time() + limit
                if show:
                    print(dec.decode(t), end="", flush=True)
        return False

    def drain():
        """Выбрасывает старые кадры (например, лишние «готово» после приветствий), пока не станет тихо."""
        quiet, end = time.time() + 0.2, time.time() + 3
        while time.time() < min(quiet, end):
            for _ in fr.feed(s.read(min(s.in_waiting, 4096) or 1)):
                quiet = time.time() + 0.2

    print("Подключаюсь...", flush=True)
    if not wait(False, 25, hello=True):
        sys.exit("Плата не отвечает: нажмите EN и попробуйте снова")
    print("Готово. Настройки: /temp 0.7, /wifi. Выход: Ctrl+C")
    lines = iter(a.c) if a.c else iter(lambda: input("\n> "), None)
    try:
        for line in lines:
            if not line.strip():
                continue
            drain()
            s.write(line.encode()[:600] + b"\n")
            if not wait(True, 45):
                print("\n[плата не ответила]")
                if a.c:
                    sys.exit(1)
    except (KeyboardInterrupt, EOFError):
        print()
    if a.c:
        print(f"[повторов отброшено: {fr.dropped}, кадров потеряно: {fr.lost}]")


if __name__ == "__main__":
    main()
