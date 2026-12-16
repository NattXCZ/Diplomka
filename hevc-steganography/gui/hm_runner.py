"""
Spouštění referenčního kodéru (TAppEncoder) a dekodéru (TAppDecoder) HM.

"""

import re
import subprocess
import threading
import time
from datetime import datetime

import config

# Návratový kód odpovídající přerušení procesu uživatelem (Ctrl+C)
CANCELLED_EXIT_CODE = 130


class HMNotConfiguredError(Exception):
    """Výjimka vyvolaná v případě, že spustitelné soubory kodéru/dekodéru HM neexistují."""
    pass


def _check_binary(path, label):
    """Ověří, jestli na zadané cestě existuje spustitelný soubor TAppEncoder nebo TAppDecoder."""
    if not path or not path.is_file():
        raise HMNotConfiguredError(
            f"{label} není nastavená nebo neexistuje:\n{path}\n\n"
            "Upravte HM_BIN_DIR v config.py."
        )


def guess_video_params(filename):
    """
    Odhadne šířku, výšku a FPS z názvu vstupního souboru YUV (pro zjednodušení testování)

    Slouží pouze k předvyplnění polí v grafickém rozhraní; do příkazové řádky
    HM se vždy předávají hodnoty potvrzené uživatelem.
    """
    params = {}
    match = re.search(r"(\d{3,4})x(\d{3,4})", filename, re.IGNORECASE)
    if match:
        params["wdt"] = match.group(1)
        params["hgt"] = match.group(2)
    fps_match = re.search(r"_(\d{2,3})fps|_(\d{2,3})(?=\.yuv)", filename, re.IGNORECASE)
    if fps_match:
        params["fr"] = fps_match.group(1) or fps_match.group(2)
    return params


def run_encode(
    video_path,
    payload_path,
    dh_id,
    width,
    height,
    fps,
    num_frames,
    qp,
    cancel_event=None,
    output_bitstream=None,
):
    """
    Sestaví příkaz a spustí TAppEncoder pro zakódování videa s vložením tajné zprávy.

    Podle identifikátoru metody (dh_id) automaticky vybere konfigurační soubor:
      - dh_id 1 (M1) a 2 (M2a): encoder_intra_main.cfg (all-intra)
      - dh_id 3 (M3c): encoder_lowdelay_P_main.cfg
    """
    _check_binary(config.ENCODER_PATH, "TAppEncoder")
    if not video_path.is_file():
        raise FileNotFoundError(f"Video soubor neexistuje: {video_path}")
    if not payload_path.is_file():
        raise FileNotFoundError(f"Soubor se zprávou neexistuje: {payload_path}")

    cfg_dir = config.HM_DIR / "cfg"
    if dh_id in (1, 2):
        cfg_file = cfg_dir / "encoder_intra_main.cfg"
    elif dh_id == 3:
        cfg_file = cfg_dir / "encoder_lowdelay_P_main.cfg"
    else:
        cfg_file = config.ENCODER_CFG_PATH
    if not cfg_file.is_file():
        cfg_file = config.ENCODER_CFG_PATH

    config.OUTPUTS_DIR.mkdir(parents=True, exist_ok=True)
    stamp = datetime.now().strftime("%Y%m%d_%H%M%S")
    if output_bitstream is None:
        output_bitstream = config.OUTPUTS_DIR / f"stego_output_dh{dh_id}_{stamp}.bin"
    output_recon = config.OUTPUTS_DIR / f"rec_dh{dh_id}_{stamp}.yuv"

    cmd = [
        str(config.ENCODER_PATH),
        "-c",
        str(cfg_file),
        "-i",
        str(video_path),
        "-b",
        str(output_bitstream),
        "-o",
        str(output_recon),
        "-wdt",
        str(width),
        "-hgt",
        str(height),
        "-fr",
        str(fps),
        "-f",
        str(num_frames),
        "-q",
        str(qp),
        "-dh",
        str(dh_id),
        "-pf",
        str(payload_path),
    ]

    if dh_id == 3:
        cmd.append("--AMP=0")
        cmd.append("--GOPSize=8")

    return _run(cmd, cancel_event=cancel_event)


def run_decode(stego_path, dh_id, cancel_event=None, output_payload=None):
    """
    Sestaví příkaz a spustí TAppDecoder pro dekódování bitového toku a extrakci zprávy.
    """
    _check_binary(config.DECODER_PATH, "TAppDecoder")
    if not stego_path.is_file():
        raise FileNotFoundError(f"Stego-video neexistuje: {stego_path}")

    stamp = datetime.now().strftime("%Y%m%d_%H%M%S")
    config.OUTPUTS_DIR.mkdir(parents=True, exist_ok=True)
    if output_payload is None:
        output_payload = config.OUTPUTS_DIR / f"extracted_secret_dh{dh_id}_{stamp}.txt"
    decoded_yuv = config.OUTPUTS_DIR / f"rec_decoded_dh{dh_id}_{stamp}.yuv"

    cmd = [
        str(config.DECODER_PATH),
        "-b",
        str(stego_path),
        "-o",
        str(decoded_yuv),
        "-dh",
        str(dh_id),
        "-pof",
        str(output_payload),
    ]
    if dh_id == 3:
        cmd.append("--GOPSize=8")

    return _run(cmd, cancel_event=cancel_event)


def _run(cmd, cancel_event=None):
    """
    Spustí externí proces HM, čte stdout/stderr a sleduje požadavek na zrušení.

    Vrací trojici (návratový_kód, standardní_výstup, chybový_výstup).
    """
    process = subprocess.Popen(
        cmd,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
        encoding="utf-8",
        errors="replace",
        bufsize=1,
    )
    out_chunks = []
    err_chunks = []

    def _read_stream(stream, target):
        """Čte výstupní proud po řádcích v samostatném vlákně, aby nedošlo k zablokování."""
        for line in iter(stream.readline, ""):
            target.append(line)
        stream.close()

    out_thread = threading.Thread(target=_read_stream, args=(process.stdout, out_chunks), daemon=True)
    err_thread = threading.Thread(target=_read_stream, args=(process.stderr, err_chunks), daemon=True)
    out_thread.start()
    err_thread.start()

    cancelled = False
    start_time = time.time()
    while process.poll() is None:
        # Kontrola požadavku uživatele na předčasné ukončení
        if cancel_event is not None and cancel_event.is_set():
            cancelled = True
            process.terminate()
            try:
                process.wait(timeout=3)
            except subprocess.TimeoutExpired:
                process.kill()
            break
        # Kontrola případného časového limitu běhu procesu
        if config.PROCESS_TIMEOUT is not None and (time.time() - start_time) > config.PROCESS_TIMEOUT:
            process.terminate()
            try:
                process.wait(timeout=3)
            except subprocess.TimeoutExpired:
                process.kill()
            out_thread.join(timeout=1)
            err_thread.join(timeout=1)
            return 1, "".join(out_chunks), "".join(err_chunks) + "\nTimeout."
        time.sleep(0.1)

    process.wait()
    out_thread.join(timeout=1)
    err_thread.join(timeout=1)
    stdout = "".join(out_chunks)
    stderr = "".join(err_chunks)
    if cancelled:
        return CANCELLED_EXIT_CODE, stdout, stderr + "\nProces byl zrušen uživatelem."
    return process.returncode, stdout, stderr
