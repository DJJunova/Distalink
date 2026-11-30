"""Development helper: answers PlayStation discovery requests like a console would.

It only implements the discovery reply (not pairing or streaming). It lets the
application and its tests show a console when no real one is switched on.

    python tools/mock_console.py [--seconds 30] [--standby] [--bind 127.0.0.1]

Binding to 127.0.0.1 (the default) keeps the traffic on the loopback interface.
"""
import argparse
import socket
import time


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--seconds", type=float, default=30.0)
    parser.add_argument("--standby", action="store_true", help="answer as a console in rest mode")
    parser.add_argument("--bind", default="127.0.0.1")
    parser.add_argument("--name", default="PS5-Simulee")
    parser.add_argument("--game", default="Jeu de test", help="game shown as running; empty: none")
    args = parser.parse_args()

    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    sock.bind((args.bind, 9302))
    sock.settimeout(0.25)

    status = "620 Server Standby" if args.standby else "200 Ok"
    lines = [
        "HTTP/1.1 " + status,
        "host-id:AABBCCDDEEFF",
        "host-type:PS5",
        "host-name:" + args.name,
        "host-request-port:997",
        "device-discovery-protocol-version:00030010",
        "system-version:12000000",
    ]
    if not args.standby and args.game:
        lines += ["running-app-name:" + args.game, "running-app-titleid:PPSA00000"]
    reply = ("\n".join(lines) + "\n").encode("ascii")

    answered = 0
    deadline = time.time() + args.seconds
    while time.time() < deadline:
        try:
            data, addr = sock.recvfrom(2048)
        except socket.timeout:
            continue
        except ConnectionResetError:
            continue
        if data.startswith(b"SRCH"):
            sock.sendto(reply, addr)
            answered += 1
    print("mock console: answered %d discovery request(s)" % answered)


if __name__ == "__main__":
    main()
