"""Důležité cesty jako TAppEncoder, TAppDecoder, .cfg a ostatní složky a soubory"""

from pathlib import Path

# Cesta ke složce gui
GUI_DIR = Path(__file__).resolve().parent

# Kořen projektu
PROJECT_ROOT = GUI_DIR.parent

# Cesta k podsložce s HM
HM_DIR = PROJECT_ROOT / "HM-master"

# Složka s binárními soubory
HM_BIN_DIR = HM_DIR / "bin" / "vs17" / "msvc-19.44" / "x86_64" / "release"

# Cesty k TAppEncoder a TAppDecoder
ENCODER_PATH = HM_BIN_DIR / "TAppEncoder.exe"
DECODER_PATH = HM_BIN_DIR / "TAppDecoder.exe"

# Konfigurační soubor ze složky cfg
ENCODER_CFG_PATH = HM_DIR / "cfg" / "encoder_randomaccess_main.cfg"

# Testovací data
VIDEOS_DIR = GUI_DIR / "data" / "videos"
PAYLOADS_DIR = GUI_DIR / "data" / "payloads"
OUTPUTS_DIR = GUI_DIR / "data" / "outputs"

# Timeout
PROCESS_TIMEOUT = None
