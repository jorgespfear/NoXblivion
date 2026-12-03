#!/usr/bin/env python3
"""Descarga de la Switch (con ftpd abierto en la consola, puerto 5000) el registro del juego y los informes de fallo nuevos.

  python3 tools/switch_ftp.py <ip> [carpeta_destino]

Baja /oblivion/log.txt y los 3 informes mas recientes de /atmosphere/crash_reports.
"""
import ftplib, os, sys, time

ip = sys.argv[1]
dst = sys.argv[2] if len(sys.argv) > 2 else "."
os.makedirs(dst, exist_ok=True)
for intento in range(60):
    try:
        f = ftplib.FTP()
        f.connect(ip, 5000, timeout=10)
        f.login()
        break
    except OSError as e:
        if intento == 59:
            sys.exit(f"[switch_ftp] sin conexion con {ip}:5000 ({e}). ¿Esta abierto ftpd en la consola?")
        time.sleep(3)

def baja(remoto, local):
    try:
        with open(local, "wb") as o:
            f.retrbinary("RETR " + remoto, o.write)
        print(f"[switch_ftp] {remoto} -> {local} ({os.path.getsize(local)} bytes)")
    except ftplib.all_errors as e:
        print(f"[switch_ftp] no se pudo bajar {remoto}: {e}")

baja("/oblivion/log.txt", os.path.join(dst, "log.txt"))
try:
    nombres = [n for n in f.nlst("/atmosphere/crash_reports") if n.endswith(".log")]
    nombres = sorted(nombres, key=lambda n: os.path.basename(n))[-3:]   # empiezan por la hora: el orden alfabetico es el temporal
    for n in nombres:
        baja(n if n.startswith("/") else "/atmosphere/crash_reports/" + n, os.path.join(dst, os.path.basename(n)))
except ftplib.all_errors as e:
    print(f"[switch_ftp] sin informes de fallo: {e}")
f.quit()
