#!/usr/bin/env python3
"""Conexion con el juego en la Switch (puerto 28771): muestra el registro y manda ordenes.

  python3 tools/switch_red.py <ip> [-t segundos] [-o fichero] [orden ...]

Al conectar llega lo ultimo del registro y despues lo nuevo en directo, durante -t segundos (por defecto 10; 0 = sin fin).
Las ordenes son las de OBLIVION_PADFILE ("a", "start", "stick_arriba 800", "foto"...) y ademas "memoria" y "salir".
"""
import argparse, socket, sys, time

ap = argparse.ArgumentParser()
ap.add_argument("ip")
ap.add_argument("-t", type=float, default=10.0)
ap.add_argument("-o", default=None, help="guardar tambien en este fichero")
ap.add_argument("-c", "--conectar", type=float, default=0.0, help="reintentar la conexion durante estos segundos")
ap.add_argument("ordenes", nargs="*")
a = ap.parse_args()

t_end_connect = time.time() + a.conectar
while True:
    try:
        s = socket.create_connection((a.ip, 28771), timeout=5)
        break
    except OSError as e:
        if time.time() > t_end_connect:
            print(f"[switch_red] sin conexion con {a.ip}:28771 ({e})", file=sys.stderr)
            sys.exit(1)
        time.sleep(2)
for o in a.ordenes:
    s.sendall((o + "\n").encode())
    time.sleep(0.3)
out = open(a.o, "ab") if a.o else None
s.settimeout(0.5)
t0 = time.time()
while a.t == 0 or time.time() - t0 < a.t:
    try:
        d = s.recv(65536)
    except socket.timeout:
        continue
    except OSError:
        break
    if not d:
        print("[switch_red] la consola cerro la conexion", file=sys.stderr)
        break
    sys.stdout.buffer.write(d); sys.stdout.flush()
    if out:
        out.write(d); out.flush()
s.close()
