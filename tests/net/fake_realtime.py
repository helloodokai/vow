"""A stand-in realtime model for the test suite: a WebSocket server that speaks OpenAI's realtime events.
Each connection: session.created; for each typed message and response.create, the reply "Hello there!" in two
pieces (and 100 ms of quiet sound with "sound"); then, as if the person spoke, "How are you?" and the reply
"Fine."; then it hangs up. Logs the key, the instructions and what was typed, one JSON line each.
    python3 fake_realtime.py PORT LOG [sound]"""
import base64, hashlib, json, socket, struct, sys, threading

PORT, LOG, SOUND = int(sys.argv[1]), sys.argv[2], "sound" in sys.argv[3:]


def log(obj):
    with open(LOG, "a") as f:
        f.write(json.dumps(obj) + "\n")


def read_exact(c, n):
    b = b""
    while len(b) < n:
        got = c.recv(n - len(b))
        if not got:
            raise ConnectionError
        b += got
    return b


def recv_frame(c):
    h = read_exact(c, 2)
    op, n = h[0] & 15, h[1] & 127
    if n == 126: n = struct.unpack(">H", read_exact(c, 2))[0]
    elif n == 127: n = struct.unpack(">Q", read_exact(c, 8))[0]
    mask = read_exact(c, 4) if h[1] & 128 else b"\0\0\0\0"
    data = bytes(b ^ mask[i % 4] for i, b in enumerate(read_exact(c, n)))
    return op, data


def send(c, obj, op=1):
    b = obj if isinstance(obj, bytes) else json.dumps(obj).encode()
    n = len(b)
    head = bytes([128 | op]) + (bytes([n]) if n < 126 else bytes([126]) + struct.pack(">H", n) if n < 65536 else bytes([127]) + struct.pack(">Q", n))
    c.sendall(head + b)


def reply(c, words):
    for w in words:
        send(c, {"type": "response.output_audio_transcript.delta", "delta": w})
        if SOUND:
            send(c, {"type": "response.output_audio.delta", "delta": base64.b64encode(b"\0\0" * 2400).decode()})
    send(c, {"type": "response.done", "response": {"status": "completed", "usage": {"input_tokens": 5, "output_tokens": 7}}})


def serve(c):
    req = b""
    while b"\r\n\r\n" not in req:
        got = c.recv(4096)
        if not got:
            return
        req += got
    head = req.split(b"\r\n\r\n")[0].decode().split("\r\n")
    hdrs = {k.strip().lower(): v.strip() for k, v in (l.split(":", 1) for l in head[1:] if ":" in l)}
    log({"path": head[0].split()[1], "auth": hdrs.get("authorization", "")})
    acc = base64.b64encode(hashlib.sha1((hdrs["sec-websocket-key"] + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11").encode()).digest()).decode()
    c.sendall(("HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
               f"Sec-WebSocket-Accept: {acc}\r\n\r\n").encode())
    send(c, {"type": "session.created", "session": {}})
    while True:
        op, data = recv_frame(c)
        if op == 8:
            return send(c, b"\x03\xe8", 8)
        if op != 1:
            continue
        ev = json.loads(data)
        if ev["type"] == "session.update":
            log({"instructions": ev["session"]["instructions"], "rate": ev["session"]["audio"]["output"]["format"]["rate"]})
        elif ev["type"] == "conversation.item.create":
            log({"said": ev["item"]["content"][0]["text"]})
        elif ev["type"] == "response.create":
            reply(c, ["Hello", " there!"])
            send(c, {"type": "conversation.item.input_audio_transcription.completed", "transcript": " How are you? "})
            reply(c, ["Fine."])
            return send(c, b"\x03\xe8", 8)


def main():
    s = socket.socket()
    s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    s.bind(("127.0.0.1", PORT))
    s.listen(8)
    while True:
        c, _ = s.accept()

        def run(c=c):
            try:
                serve(c)
            except (ConnectionError, OSError, KeyError, ValueError):
                pass
            finally:
                c.close()
        threading.Thread(target=run, daemon=True).start()


main()
