"""
Výpočet hodnoticích metrik pro HEVC steganografii (metody -dh 1, 2 i 3).
"""

import argparse
import re
import sys
from pathlib import Path

import numpy as np
from skimage.metrics import structural_similarity as ssim

import config
from hm_runner import guess_video_params

# Regulární výraz pro vyhledání časového razítka YYYYMMDD_HHMMSS v názvech výstupních souborů
STAMP_RE = re.compile(r"(\d{8}_\d{6})")

# Běžná standardní rozlišení videosekvencí pro automatickou kontrolu rozložení YUV
COMMON_SIZES = (
    (176, 144),
    (352, 288),
    (416, 240),
    (832, 480),
    (1280, 720),
    (1920, 1080),
)


def yuv420_frame_bytes(width, height):
    """Vrátí velikost jednoho nekomprimovaného snímku YUV 4:2:0 v bajtech (Y + U + V)."""
    return int(width * height * 1.5)


def count_yuv_frames(file_path, width, height):
    """Spočítá celkový počet kompletních snímků uložených v souboru YUV."""
    size = Path(file_path).stat().st_size
    frame_bytes = yuv420_frame_bytes(width, height)
    if frame_bytes <= 0:
        return 0
    return size // frame_bytes


def yuv_layout_ok(file_path, width, height):
    """Ověří, zda velikost souboru YUV přesně odpovídá celočíselnému násobku snímků daného rozlišení."""
    size = Path(file_path).stat().st_size
    frame_bytes = yuv420_frame_bytes(width, height)
    return frame_bytes > 0 and size % frame_bytes == 0 and size >= frame_bytes


def load_yuv420p(file_path, width, height, num_frames):
    """Načte video YUV 4:2:0 ze souboru a vrátí jasovou složku (Luma, Y) jako 3D pole NumPy."""
    file_path = Path(file_path)
    frame_size_y = width * height
    frame_size_uv = (width // 2) * (height // 2)
    frame_total_bytes = frame_size_y + 2 * frame_size_uv

    y_frames = []
    with open(file_path, "rb") as file_obj:
        for _ in range(num_frames):
            raw_frame = file_obj.read(frame_total_bytes)
            if len(raw_frame) < frame_total_bytes:
                break
            y_data = np.frombuffer(raw_frame[:frame_size_y], dtype=np.uint8)
            y_frames.append(y_data.reshape((height, width)))

    return np.array(y_frames)


def calculate_mse_psnr(original, stego):
    """Vypočte MSE a PSNR v dB pro Y složku."""
    mse = np.mean((original.astype(np.float64) - stego.astype(np.float64)) ** 2)
    if mse == 0:
        return 0.0, float("inf")
    max_pixel = 255.0
    psnr = 10.0 * np.log10((max_pixel ** 2) / mse)
    return mse, psnr


def calculate_ssim(original, stego):
    """Vypočte SSIM přes všechny snímky jasové složky."""
    if original.shape != stego.shape:
        raise ValueError("Videa musí mít stejné rozměry a počet snímků.")

    ssim_values = []
    for orig_frame, stego_frame in zip(original, stego):
        ssim_values.append(ssim(orig_frame, stego_frame, data_range=255))
    return float(np.mean(ssim_values))


def _normalize_bits(bits):
    """Převede vstupní bitovou reprezentaci (řetězec, seznam, pole) na seznam znaků '0' a '1'."""
    if bits is None:
        return []
    if isinstance(bits, np.ndarray):
        bits = bits.tolist()
    if isinstance(bits, (list, tuple)):
        return [str(value) for value in bits]
    if isinstance(bits, str):
        return list(bits)
    return list(str(bits))


def bytes_to_bits(data, actual_bit_count=None):
    """Převede bajty na seznam bitů a volitelně ořízne na skutečný počet bitů."""
    bits = []
    for byte in data:
        for shift in range(7, -1, -1):
            bits.append((byte >> shift) & 1)
    if actual_bit_count is not None:
        if actual_bit_count < 0:
            raise ValueError("actual_bit_count nesmí být záporné.")
        return bits[:actual_bit_count]
    return bits


def bits_from_file(file_path, actual_bit_count=None):
    """Načte bajty souboru a převede je na bity."""
    if file_path is None:
        return []
    path = Path(file_path)
    if not path.is_file():
        return []
    return bytes_to_bits(path.read_bytes(), actual_bit_count=actual_bit_count)


def evaluate_ber_details(
    orig_bits,
    recv_bits,
    requested_bits=None,
    actual_extracted_bits=None,
    exact_lengths_known=True,
):
    """Vyhodnotí BER pouze nad skutečně přeneseným společným prefixem bitů."""
    orig = _normalize_bits(orig_bits)
    recv = _normalize_bits(recv_bits)

    req_bits = len(orig) if requested_bits is None else int(requested_bits)
    ext_bits = len(recv) if actual_extracted_bits is None else int(actual_extracted_bits)

    if not exact_lengths_known or req_bits <= 0:
        return {
            "requested_bits": req_bits,
            "extracted_bits": actual_extracted_bits,
            "correct_bits": 0,
            "error_bits": 0,
            "ber": None,
        }

    comparable_bits = min(len(orig), len(recv), ext_bits)
    if comparable_bits <= 0:
        return {
            "requested_bits": req_bits,
            "extracted_bits": ext_bits,
            "correct_bits": 0,
            "error_bits": 0,
            "ber": None,
        }

    a = np.array(orig[:comparable_bits])
    b = np.array(recv[:comparable_bits])
    error_bits = int(np.sum(a != b))
    correct_bits = int(comparable_bits - error_bits)
    ber = float(error_bits / comparable_bits)
    return {
        "requested_bits": req_bits,
        "extracted_bits": ext_bits,
        "correct_bits": correct_bits,
        "error_bits": error_bits,
        "ber": ber,
    }


def calculate_bitrate_kbps(bitstream_path, frame_count, fps):
    """Vypočte průměrný datový tok komprimovaného bitového toku HEVC v kbit/s."""
    if fps <= 0:
        raise ValueError("FPS musí být kladné číslo.")
    if frame_count <= 0:
        raise ValueError("Počet snímků musí být kladné číslo.")
    size_bits = Path(bitstream_path).stat().st_size * 8
    duration = frame_count / fps
    return (size_bits / duration) / 1000.0


def _compute_yuv_pair_metrics(orig_yuv, target_yuv, width, height, frames, label="rec"):
    """Načte původní a cílové YUV a vrátí (mse, psnr, ssim, used_frames) nebo None."""
    if target_yuv is None or not Path(target_yuv).is_file():
        return None
    orig_y = load_yuv420p(orig_yuv, width, height, frames)
    target_y = load_yuv420p(target_yuv, width, height, frames)

    n_orig, n_target = len(orig_y), len(target_y)
    if n_orig == 0 or n_target == 0:
        raise ValueError(
            f"Nepodařilo se načíst snímky (orig={n_orig}, {label}={n_target}). "
            "Zkontrolujte šířku, výšku a že YUV je 4:2:0."
        )
    used_frames = frames
    if n_orig != n_target:
        n = min(n_orig, n_target)
        print(
            f"POZOR: různý počet snímků orig={n_orig} vs {label}={n_target}. "
            f"Metriky se počítají z prvních {n} snímků."
        )
        orig_y = orig_y[:n]
        target_y = target_y[:n]
        used_frames = n

    mse, psnr = calculate_mse_psnr(orig_y, target_y)
    ssim_val = calculate_ssim(orig_y, target_y)
    return mse, psnr, ssim_val, used_frames


def evaluate_hevc_stego(
    orig_yuv,
    decoded_yuv,
    stego_bin,
    cover_bin,
    width,
    height,
    frames,
    fps,
    orig_msg_bits,
    extracted_msg_bits,
    requested_bits=None,
    actual_extracted_bits=None,
    exact_lengths_known=True,
):
    """Provede výpočet metrik nad dekódovaným výstupem."""
    dec_metrics = _compute_yuv_pair_metrics(orig_yuv, decoded_yuv, width, height, frames, label="dec")

    used_frames = frames
    if dec_metrics is not None:
        _, psnr_dec, ssim_dec, used_frames = dec_metrics
    else:
        psnr_dec, ssim_dec = None, None

    ber_info = evaluate_ber_details(
        orig_msg_bits,
        extracted_msg_bits,
        requested_bits=requested_bits,
        actual_extracted_bits=actual_extracted_bits,
        exact_lengths_known=exact_lengths_known,
    )

    stego_br = (
        calculate_bitrate_kbps(stego_bin, used_frames, fps)
        if (stego_bin and Path(stego_bin).is_file())
        else None
    )

    result = {
        "PSNR_dec [dB]": psnr_dec,
        "SSIM_dec": ssim_dec,
        "BER": ber_info["ber"],
        "Požadováno bitů": ber_info["requested_bits"],
        "Extrahováno bitů": ber_info["extracted_bits"],
        "Správně extrahováno bitů": ber_info["correct_bits"],
        "Chybných bitů": ber_info["error_bits"],
        "Bitrate [kbps]": stego_br,
    }

    if stego_br is not None and cover_bin and Path(cover_bin).is_file():
        cover_br = calculate_bitrate_kbps(cover_bin, used_frames, fps)
        if cover_br > 0:
            result["Bitrate Increase [%]"] = ((stego_br - cover_br) / cover_br) * 100.0

    return result


def get_latest_file(directory, pattern):
    """Vyhledá v daném adresáři nejnovější soubor odpovídající zadanému vzoru."""
    files = list(Path(directory).glob(pattern))
    if not files:
        return None
    return max(files, key=lambda item: item.stat().st_mtime)


def parse_dh_from_filename(file_path):
    """Extrahuje identifikátor steganografické metody (-dh) z názvu souboru."""
    if file_path is None:
        return None
    match = re.search(r"dh(\d+)", Path(file_path).name)
    if not match:
        return None
    return int(match.group(1))


def parse_stamp(file_path):
    """Extrahuje časové razítko YYYYMMDD_HHMMSS z názvu souboru pro párování výstupů."""
    if file_path is None:
        return None
    match = STAMP_RE.search(Path(file_path).name)
    return match.group(1) if match else None


def _as_path(value):
    """Převede cestu na objekt Path a ověří existenci souboru."""
    if value is None:
        return None
    path = Path(value)
    if not path.is_file():
        print(f"CHYBA: soubor neexistuje: {path}")
        raise SystemExit(1)
    return path


def _prompt_path(label, candidates):
    """Vyzve uživatele v konzoli k výběru jednoho z nalezených souborů."""
    if not candidates:
        raw = input(f"{label} (cesta k souboru): ").strip().strip('"')
        if not raw:
            return None
        path = Path(raw)
        return path if path.is_file() else None

    print(f"\n{label}:")
    for index, item in enumerate(candidates, start=1):
        print(f"  {index}) {item}")
    print("  0) zadat cestu ručně")
    raw = input("Volba: ").strip()
    if raw == "0":
        typed = input("Cesta: ").strip().strip('"')
        path = Path(typed)
        return path if path.is_file() else None
    try:
        choice = int(raw)
    except ValueError:
        return candidates[0]
    if 1 <= choice <= len(candidates):
        return candidates[choice - 1]
    return candidates[0]


def _latest_stego_bin(outputs_dir, dh_id=None):
    """Najde nejnovější stego bitový tok (vynechává referenční covery dh0)."""
    files = []
    for path in Path(outputs_dir).glob("stego_output_dh*.bin"):
        found_dh = parse_dh_from_filename(path)
        if found_dh in (None, 0):
            continue
        if dh_id is not None and found_dh != dh_id:
            continue
        files.append(path)
    if not files:
        return None
    return max(files, key=lambda item: item.stat().st_mtime)


def _file_with_stamp(directory, pattern):
    """Najde soubor odpovídající masce (typicky se shodným časovým razítkem)."""
    matches = list(Path(directory).glob(pattern))
    if not matches:
        return None
    if len(matches) == 1:
        return matches[0]
    return max(matches, key=lambda item: item.stat().st_mtime)


def _matching_orig_videos(videos_dir, rec_path):
    """Vyhledá vstupní videa YUV, jejichž rozlišení a velikost odpovídají rekonstruovanému YUV."""
    matches = []
    for video in sorted(Path(videos_dir).glob("*.yuv")):
        guessed = guess_video_params(video.name)
        if "wdt" not in guessed or "hgt" not in guessed:
            continue
        width = int(guessed["wdt"])
        height = int(guessed["hgt"])
        if yuv_layout_ok(video, width, height) and yuv_layout_ok(rec_path, width, height):
            matches.append(video)
    return matches


def _sizes_that_fit(file_path):
    """Zjistí, která ze standardních rozlišení odpovídají velikosti daného souboru YUV."""
    found = []
    for width, height in COMMON_SIZES:
        if yuv_layout_ok(file_path, width, height):
            frames = count_yuv_frames(file_path, width, height)
            found.append((width, height, frames))
    return found


def resolve_resolution(orig_yuv, rec_yuv, width, height):
    """
    Určí a ověří shodné rozlišení (šířku a výšku) pro originální i rekonstruované video.

    Zajišťuje, aby se metriky PSNR a SSIM nepočítaly nad soubory rozdílných rozměrů.
    """
    if width and height:
        if not yuv_layout_ok(orig_yuv, width, height):
            print(
                f"CHYBA: orig YUV ({orig_yuv.name}, {orig_yuv.stat().st_size} B) "
                f"není celé snímky {width}x{height}."
            )
            raise SystemExit(1)
        if rec_yuv is not None and not yuv_layout_ok(rec_yuv, width, height):
            rec_guess = _sizes_that_fit(rec_yuv)
            print(
                f"CHYBA: dekódované YUV ({rec_yuv.name}, {rec_yuv.stat().st_size} B) "
                f"není celé snímky {width}x{height}."
            )
            if rec_guess:
                hint = ", ".join(f"{w}x{h} ({n} snímků)" for w, h, n in rec_guess)
                print(f"  Dekódované YUV sedí na: {hint}")
            print("  Zadejte --width/--height stejné, s jakými jste kódovali, a stejné orig YUV.")
            raise SystemExit(1)
        return width, height

    guessed = guess_video_params(orig_yuv.name)
    if "wdt" in guessed and "hgt" in guessed:
        width = int(guessed["wdt"])
        height = int(guessed["hgt"])
        if yuv_layout_ok(orig_yuv, width, height) and (rec_yuv is None or yuv_layout_ok(rec_yuv, width, height)):
            return width, height
        print(
            f"CHYBA: z názvu orig vychází {width}x{height}, ale dekódované YUV "
            f"({rec_yuv.stat().st_size} B) na to nesedí."
        )
        rec_guess = _sizes_that_fit(rec_yuv)
        orig_guess = _sizes_that_fit(orig_yuv)
        if rec_guess:
            print("  Dekódované YUV sedí na: " + ", ".join(f"{w}x{h} ({n} sn.)" for w, h, n in rec_guess))
        if orig_guess:
            print("  Orig sedí na: " + ", ".join(f"{w}x{h} ({n} sn.)" for w, h, n in orig_guess))
        print("  PSNR nelze počítat, dokud orig a dekódované YUV nemají stejné rozlišení.")
        raise SystemExit(1)

    print("CHYBA: v názvu orig YUV není WxH (např. 352x288). Zadejte --width a --height.")
    raise SystemExit(1)


def parse_args():
    """Zpracuje argumenty příkazové řádky pro skript metrics.py."""
    parser = argparse.ArgumentParser(
        description="Metriky HEVC stego: orig YUV vs rec_decoded_dh (dekodér), BER vs payload."
    )
    parser.add_argument("--orig", help="Původní cover YUV (to, co šlo do -i).")
    parser.add_argument("--decoded-yuv", help="Rekonstrukce dekodéru rec_decoded_dhN_TIMESTAMP.yuv")
    parser.add_argument("--bin", help="Stego bitstream stego_output_dhN_TIMESTAMP.bin")
    parser.add_argument("--cover", help="Cover bitstream dh0 (volitelné, pro BIR).")
    parser.add_argument("--payload", help="Vložená zpráva (.txt / binární payload).")
    parser.add_argument("--extracted", help="Extrahovaná zpráva (.txt / binární výstup).")
    parser.add_argument("--extracted-bits", type=int, help="Skutečný počet extrahovaných datových bitů (bez paddingu).")
    parser.add_argument(
        "--unknown-bit-count",
        action="store_true",
        help="Označit přesný počet extrahovaných bitů jako neznámý (BER pak bude nedostupné).",
    )
    parser.add_argument("--dh", type=int, choices=(0, 1, 2, 3), help="0=cover bez metody, 1/2/3=stego.")
    parser.add_argument("--width", type=int, help="Šířka (musí sedět s -wdt při kódování).")
    parser.add_argument("--height", type=int, help="Výška (musí sedět s -hgt při kódování).")
    parser.add_argument("--fps", type=float, help="Snímková frekvence.")
    parser.add_argument("--frames", type=int, help="Počet snímků (jinak z velikosti dekódovaného YUV).")
    return parser.parse_args()


def main():
    """Hlavní řídicí funkce: spáruje soubory, spočítá metriky a vypíše přehled."""
    args = parse_args()
    outputs_dir = config.OUTPUTS_DIR
    videos_dir = config.VIDEOS_DIR
    payloads_dir = config.PAYLOADS_DIR

    # 1. Vyhledání stego bitového toku (.bin) a určení metody i časového razítka
    stego_bin = _as_path(args.bin) if args.bin else _latest_stego_bin(outputs_dir, args.dh)
    if stego_bin is None:
        stego_bin = _prompt_path("Stego bitstream (.bin)", list(outputs_dir.glob("stego_output_dh[123]_*.bin")))
    if stego_bin is None:
        print("CHYBA: chybí stego bitstream.")
        raise SystemExit(1)

    dh_id = args.dh if args.dh is not None else parse_dh_from_filename(stego_bin)
    if dh_id not in (0, 1, 2, 3):
        print("CHYBA: z názvu .bin nejde poznat metodu. Zadejte --dh 0|1|2|3.")
        raise SystemExit(1)

    stamp = parse_stamp(stego_bin)

    # 2. Spárování dekódované sekvence YUV (rec_decoded_dh*)
    if args.decoded_yuv:
        decoded_yuv = _as_path(args.decoded_yuv)
    elif stamp:
        decoded_yuv = _file_with_stamp(outputs_dir, f"rec_decoded_dh{dh_id}_{stamp}.yuv")
    else:
        decoded_yuv = get_latest_file(outputs_dir, f"rec_decoded_dh{dh_id}_*.yuv")

    if decoded_yuv is None:
        print("POZOR: chybí rec_decoded_dh YUV dekodéru, PSNR_dec a SSIM_dec budou nedostupné.")

    # 3. Dohledání původního nekomprimovaného videa YUV
    if args.orig:
        orig_yuv = _as_path(args.orig)
    else:
        candidates = _matching_orig_videos(videos_dir, decoded_yuv) if decoded_yuv else list(videos_dir.glob("*.yuv"))
        if len(candidates) == 1:
            orig_yuv = candidates[0]
        else:
            orig_yuv = _prompt_path("Původní cover YUV", candidates or list(videos_dir.glob("*.yuv")))
    if orig_yuv is None:
        print("CHYBA: chybí orig YUV.")
        raise SystemExit(1)

    # 4. Dohledání původní a extrahované zprávy a referenčního coveru (-dh 0)
    if dh_id == 0 and not args.payload:
        orig_txt = None
    elif args.payload:
        orig_txt = _as_path(args.payload)
    else:
        orig_txt = get_latest_file(payloads_dir, "*.txt")
        if orig_txt is None:
            orig_txt = _prompt_path("Vložená zpráva", list(payloads_dir.glob("*.txt")))

    if dh_id == 0 and not args.extracted:
        extracted_txt = None
    elif args.extracted:
        extracted_txt = _as_path(args.extracted)
    elif stamp:
        extracted_txt = (
            _file_with_stamp(outputs_dir, f"extracted_secret_dh{dh_id}_{stamp}.txt")
            or get_latest_file(outputs_dir, f"extracted_secret_dh{dh_id}_*.txt")
            or get_latest_file(outputs_dir, "extracted_*.txt")
        )
    else:
        extracted_txt = get_latest_file(outputs_dir, "extracted_*.txt")

    if args.cover:
        cover_bin = _as_path(args.cover)
    elif dh_id == 0:
        cover_bin = None
    elif stamp:
        cover_bin = (
            _file_with_stamp(outputs_dir, f"stego_output_dh0_{stamp}.bin")
            or get_latest_file(outputs_dir, "stego_output_dh0_*.bin")
        )
    else:
        cover_bin = get_latest_file(outputs_dir, "stego_output_dh0_*.bin")

    # 5. Ověření rozlišení, FPS a počtu snímků před samotným výpočtem
    width, height = resolve_resolution(orig_yuv, decoded_yuv, args.width, args.height)

    guessed = guess_video_params(orig_yuv.name)
    fps = args.fps if args.fps is not None else float(guessed.get("fr", 0) or 0)
    if fps <= 0:
        raw = input("FPS (např. 30): ").strip()
        try:
            fps = float(raw)
        except ValueError:
            fps = 0.0
    if fps <= 0:
        print("CHYBA: zadejte --fps.")
        raise SystemExit(1)

    dec_frames = count_yuv_frames(decoded_yuv, width, height) if decoded_yuv else 0
    orig_frames = count_yuv_frames(orig_yuv, width, height)
    frames = args.frames if args.frames is not None else (dec_frames if dec_frames > 0 else orig_frames)
    if frames <= 0:
        print("CHYBA: v YUV nejsou žádné snímky pro dané rozlišení.")
        raise SystemExit(1)
    if decoded_yuv and frames > dec_frames:
        print(f"CHYBA: --frames={frames}, ale decoded má jen {dec_frames} snímků.")
        raise SystemExit(1)
    if frames > orig_frames:
        print(f"CHYBA: --frames={frames}, ale orig má jen {orig_frames} snímků.")
        raise SystemExit(1)

    ext_bits = args.extracted_bits
    exact_lengths_known = not args.unknown_bit_count

    orig_bits = bits_from_file(orig_txt) if orig_txt else []
    recv_bits = bits_from_file(extracted_txt, actual_bit_count=ext_bits) if extracted_txt else []
    if not orig_txt:
        print("POZOR: chybí payload, BER bude nedostupné.")
    if not extracted_txt:
        print("POZOR: chybí extrahovaná zpráva, BER bude nedostupné.")

    # 6. Výpočet a výpis výsledných metrik
    result = evaluate_hevc_stego(
        orig_yuv=orig_yuv,
        decoded_yuv=decoded_yuv,
        stego_bin=stego_bin,
        cover_bin=cover_bin,
        width=width,
        height=height,
        frames=frames,
        fps=fps,
        orig_msg_bits=orig_bits,
        extracted_msg_bits=recv_bits,
        requested_bits=len(orig_bits) if orig_txt else None,
        actual_extracted_bits=ext_bits if ext_bits is not None else (len(recv_bits) if extracted_txt else None),
        exact_lengths_known=exact_lengths_known,
    )

    print("--- Výsledné metriky ---")
    for key, value in result.items():
        if value is None:
            print(f"  {key}: nedostupné")
        elif isinstance(value, bool):
            print(f"  {key}: {'ano' if value else 'ne'}")
        elif isinstance(value, float):
            if "Bitrate [kbps]" in key:
                print(f"  {key}: {value:.2f}")
            elif "BER" in key or "SSIM" in key:
                print(f"  {key}: {value:.6f}")
            else:
                print(f"  {key}: {value:.4f}")
        else:
            print(f"  {key}: {value}")


if __name__ == "__main__":
    try:
        main()
    except KeyboardInterrupt:
        print("\nPřerušeno.", file=sys.stderr)
        raise SystemExit(130)
