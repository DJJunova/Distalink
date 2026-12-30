#!/usr/bin/env python3
"""Pretends to be the services that tell which games were played: Sony's sign-in and list of
games, Xbox Live's history, and the servers of their pictures. The games are made up.

    python tools/mock_games.py [port]     then: Distalink.exe --dev-games http://127.0.0.1:8099

    --ask        the sign-in page asks for something instead of going back at once (a button does)
    --refuse     the session is turned down when it is renewed
    --down       the lists answer "service unavailable"
"""
import json
import struct
import sys
import time
import zlib
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import parse_qs, urlparse

FLAGS = {a for a in sys.argv[1:] if a.startswith("--")}
PORT = next((int(a) for a in sys.argv[1:] if a.isdigit()), 8099)
REDIRECT = "com.scee.psxandroid.scecompcall://redirect"
GAMES = ["Lumen Rally\u2122", "Orbital Drift", "The Last Lighthouse Keeper", "Café Noir : l’enquête", "Mossback", "Paper Kingdoms\u00ae II",
         "Tide & Thunder", "Neon Courier", "Ashfall", "Quiet Peaks", "Gridlock 88", "Hollow Garden", "Starling", "Old Iron"]


def ago(hours):
    return time.strftime("%Y-%m-%dT%H:%M:%S", time.gmtime(time.time() - hours * 3600)) + ".120Z"


def playstation():
    titles = [{"titleId": f"PPSA{i:05d}_00", "name": name, "localizedName": name,
               "imageUrl": f"https://image.api.playstation.com/vulcan/ap/rnd/{i}.png", "category": "ps5_native_game",
               "lastPlayedDateTime": ago(2 + i * i * 9), "playDuration": f"PT{(i * 37) % 90 + 1}H{(i * 13) % 60}M5S"} for i, name in enumerate(GAMES)]
    return {"titles": titles, "totalItemCount": len(titles)}


def xbox():
    titles = [{"titleId": str(1000 + i), "name": name, "type": "Game", "devices": ["PC"] if i == 2 else ["XboxSeries"],
               "displayImage": f"http://store-images.s-microsoft.com/image/apps.{i}", "images": None,
               "titleHistory": {"lastTimePlayed": ago(5 + i * 30), "visible": True, "canHide": True}} for i, name in enumerate(GAMES[6:])]
    return {"xuid": "1", "titles": titles}


def picture(text, size=440):
    seed = zlib.crc32(text.encode())
    a, b = [(seed >> s) & 0xFF for s in (0, 8, 16)], [(seed >> s) & 0xFF for s in (5, 13, 21)]
    rows = bytearray()
    for y in range(size):
        k = y / size
        ground = bytes(int(p * (1 - k) + q * k) for p, q in zip(a, b))
        disc = bytes(min(255, c + 70) for c in ground)
        half = int(max(0, 110 ** 2 - (y - 190) ** 2) ** 0.5)
        rows += b"\0" + ground * (size // 2 - half) + disc * (2 * half) + ground * (size - size // 2 - half)
    chunk = lambda kind, data: struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))
    return b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", size, size, 8, 2, 0, 0, 0)) + chunk(b"IDAT", zlib.compress(bytes(rows))) + chunk(b"IEND", b"")


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def answer(self, status, body=b"", kind="application/json", headers=()):
        if isinstance(body, dict):
            body = json.dumps(body).encode()
        self.send_response(status)
        self.send_header("Content-Type", kind)
        self.send_header("Content-Length", str(len(body)))
        for name, value in headers:
            self.send_header(name, value)
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self):
        url = urlparse(self.path)
        if url.path == "/oauth/authorize":
            back = f"{REDIRECT}/?code=v3.TEST&cid=1"
            if parse_qs(url.query).get("redirect_uri") != [REDIRECT]:
                self.answer(400, {"error": "invalid_request"})
            elif "--ask" in FLAGS:
                self.answer(200, f'<!doctype html><meta charset="utf-8"><h1>Sony (essai)</h1><p><a id="go" href="{back}">Accepter</a>'.encode(), "text/html")
            else:
                self.answer(302, headers=[("Location", back)])
        elif url.path.startswith("/api/gamelist/v2/users/me/titles"):
            if "--down" in FLAGS:
                self.answer(503, {"error": {"message": "maintenance"}})
            elif self.headers.get("Authorization") != "Bearer access":
                self.answer(401, {"error": {"message": "OAuth token not provided"}})
            else:
                self.answer(200, playstation())
        elif url.path.startswith("/users/xuid("):
            if not (self.headers.get("Authorization") or "").startswith("XBL3.0 x=") or self.headers.get("x-xbl-contract-version") != "2":
                self.answer(401)
            else:
                self.answer(503 if "--down" in FLAGS else 200, xbox())
        elif url.path.startswith("/picture/"):
            if url.path.endswith("/4.png"):
                self.answer(404)  # (one of them has none)
            else:
                self.answer(200, picture(url.path), "image/png")
        else:
            self.answer(404)

    def do_POST(self):
        form = parse_qs(self.rfile.read(int(self.headers.get("Content-Length") or 0)).decode())
        grant = form.get("grant_type", [""])[0]
        if urlparse(self.path).path != "/oauth/token" or not (self.headers.get("Authorization") or "").startswith("Basic "):
            self.answer(400, {"error": "invalid_request"})
        elif grant == "authorization_code" and form.get("code") != ["v3.TEST"] or grant == "refresh_token" and (form.get("refresh_token") != ["refresh"] or "--refuse" in FLAGS):
            self.answer(400, {"error": "invalid_grant", "error_description": "Invalid refresh token"})
        else:
            self.answer(200, {"access_token": "access", "refresh_token": "refresh", "expires_in": 3599, "scope": "psn:mobile.v2.core psn:clientapp"})

    def log_message(self, form, *args):
        print(form % args, flush=True)


print(f"http://127.0.0.1:{PORT}", *sorted(FLAGS), flush=True)
server = ThreadingHTTPServer(("127.0.0.1", PORT), Handler)
server.handle_error = lambda *_: None  # (a connection the program let go of)
server.serve_forever()
