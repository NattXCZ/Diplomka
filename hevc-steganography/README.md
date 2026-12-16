# HEVC Steganography (`hevc-steganography`)

Tento projekt tvoří kompletní elektronickou přílohu a text diplomové práce **Analýza steganografických metod pro video standard HEVC**. Obsahuje zdrojové soubory textu práce (`text/`), praktickou implementaci tří steganografických metod v referenčním softwaru **HM (HEVC Test Model)** v jazyce C++ a řídicí nadstavbu včetně grafického rozhraní a skriptu pro výpočet metrik v jazyce Python:

1. **Metoda M1: DCT/DST -- transformační koeficienty (`-dh 1`, Chang et al.)**: Vkládá tajnou zprávu do parity vybraných nenulových kvantovaných transformačních koeficientů (QDCT/QDST) jasového rezidua v intrakódovaných snímcích (jednotky TU velikosti 4×4 a 8×8). Podle intra predikčních módů sousedních bloků rozlišuje pět případů propagace chyb (Case 1--5) a využívá kompenzační vzory pro zachování chráněných hraničních vzorků. Využívá konfiguraci `all-intra` (`encoder_intra_main.cfg`).

2. **Metoda M2a: IPM -- intra predikční módy (`-dh 2`, Wang et al.)**: Skrývá informaci do volby intra predikčního módu (IPM) jasových predikčních jednotek (PU) v intrakódovaných snímcích (ponechání módu nebo posun o ±1 u směrových módů). K omezení narušení MPM kontextu sousedních bloků rozděluje PU do tří izolovaných kanálů a využívá dvouprůchodové kódování snímku spolu s dvouvrstvým kódováním STC. Využívá konfiguraci `all-intra` (`encoder_intra_main.cfg`).

3. **Metoda M3c: A-SAMVP -- AMVP index (`-dh 3`, Liu et al.)**: Pracuje v interpredikční doméně a jako nosný prvek využívá index kandidáta v seznamu pokročilé predikce pohybu AMVP (`0` nebo `1`) u inter PU mimo režim *merge* (s platným referenčním indexem a alespoň dvěma kandidáty), přičemž při změně indexu přepočítává rozdílový vektor MVD. Využívá dvouprůchodové zpracování skupiny snímků (GOP) a binární kódování STC v profilu `lowdelay P` (`encoder_lowdelay_P_main.cfg`).

## Struktura projektu

- `HM-master/`: Modifikovaný referenční software HM (C++)
  - `bin/`: Spustitelné soubory `TAppEncoder` a `TAppDecoder`
  - `cfg/`: Konfigurační soubory kodéru (`encoder_intra_main.cfg`, `encoder_lowdelay_P_main.cfg` aj.)
  - `source/Lib/TLibCommon/`: Přidané steganografické třídy (`DataHidingManager`, `DataHidingStrategy`, `Method1DCT_DST`, `Method2AIPM`, `Method2AIPM_SEI`, `Method3ASAMVP`, `Method3ASAMVP_SEI`)
  - `source/Lib/TLibStc/`: Rozhraní (`stc_hm_api`) propojující HM se syndromovým kodérem STC
- `gui/`: Grafické uživatelské rozhraní a skripty v jazyce Python
    - `data/`: Pracovní složky (`videos/` pro vstupní sekvence `.yuv`, `payloads/` pro zprávy, `outputs/` pro výstupní bitové toky a rekonstrukce, `origHM/` s referenčními krycími videi (*cover*) zakódovanými bez vkládání zprávy, `-dh 0`)
  - `main.py`: Hlavní spouštěcí skript grafického rozhraní
  - `hm_runner.py`: Sestavování příkazů a řízení procesů `TAppEncoder` a `TAppDecoder`
  - `metrics.py`: Skript pro výpočet metrik (PSNR, SSIM, BER, BIR)
  - `methods_info.py`: Metadata a popisy metod pro GUI
  - `config.py`: Cesty ke spustitelným souborům HM a pracovním složkám
  - `requirements.txt`: Seznam externích knihoven Pythonu
  - `README.md`: Návod vztažený ke grafické nadstavbě
- `third_party/`: Zdrojové soubory syndromového kodéru STC z Binghamton University
- `text/`: Zdrojový text diplomové práce v LaTeXu (`kidiplom.tex`), bibliografie a obrázky
- `README.md`: Tento přehledový dokument

## Instalace a spuštění

### Požadavky

 Operační systém **Windows 10/11 (64bit)**
- **Visual Studio 2022** s komponentou *Vývoj desktopových aplikací v C++* (obsahuje i nástroj **CMake**) pro případný překlad C++ zdrojových kódů HM
- **Python 3.10 nebo novější** (včetně modulu `tkinter`)

### 1. Překlad referenčního softwaru HM (C++)

Pokud jsou ve složce `HM-master/bin/` již připraveny spustitelné soubory `TAppEncoder.exe` a `TAppDecoder.exe`, nemusíte nic překládat. Jinak je sestavte ze zdrojových kódů v konfiguraci **Release** pro platformu **x64**. Řešení pro Visual Studio se vygeneruje nástrojem CMake (složka `HM-master/build/` v odevzdané verzi není, vytvoří se tímto postupem):

1. Otevřete PowerShell a přejděte do složky `HM-master`.
2. Vygenerujte řešení:

   ```powershell
   mkdir build
   cd build
   cmake .. -G "Visual Studio 17 2022" -A x64
   ```

3. Otevřete vygenerované `build\HM.sln` ve **Visual Studiu 2022**, zvolte konfiguraci `Release` a platformu `x64` a sestavte projekty `TAppEncoder` a `TAppDecoder`.
4. Zachovejte umístění výstupních binárních souborů očekávané aplikací (viz `gui/config.py`).
Správnost sestavení lze ověřit spuštěním `TAppEncoder.exe` bez argumentů -- nápověda musí obsahovat přepínače `-dh`, `-pf` a `-pof`.

### 2. Instalace a spuštění nadstavby v jazyce Python

1. Ověřte v souboru `gui/config.py`, že cesty ke spustitelným souborům `TAppEncoder` a `TAppDecoder` a pracovním složkám odpovídají umístění projektu.

2. Otevřete příkazový řádek nebo PowerShell a přejděte do složky `gui`:

   ```powershell
   cd gui
   ```

3. Vytvořte virtuální prostředí a nainstalujte závislosti z `requirements.txt` (potřebné pro `metrics.py`; samotné GUI využívá standardní knihovnu Pythonu):

   ```powershell
   python -m venv .venv
   .venv\Scripts\Activate.ps1
   python -m pip install -r requirements.txt
   ```


4. Spusťte grafické rozhraní:

   ```powershell
   python main.py
   ```

*Poznámka: Kodér i dekodér HM lze spouštět také přímo z příkazové řádky pomocí přepínačů `-dh <0|1|2|3>`, `-pf <vstupni_zprava.txt>` a `-pof <vystupni_zprava.txt>`.*

## Podrobný návod práce s programem

Po spuštění `main.py` se zobrazí hlavní nabídka se třemi volbami: **Kódovat**, **Dekódovat** a **Informace o metodách**. Pracovní složky v `gui/data/` se při prvním spuštění automaticky ověří či vytvoří.

### Vkládání zprávy (Kódovat)

1. Vyberte metodu (**DCT/DST**, **IPM** nebo **A-SAMVP**).
2. Tlačítkem **Vybrat video** zvolte videosekvenci `.yuv` (4:2:0, 8 bitů na vzorek).
3. Zkontrolujte parametry videa (**Šířka**, **Výška**, **FPS**, **Snímky**, **QP**; výchozí hodnoty jsou 352×288, 30 FPS, 48 snímků a QP = 32). Šířka i výška musí být sudá čísla v rozsahu 16--7680 pixelů a QP v rozsahu 0--51. Odhad z názvu souboru slouží jen pro předvyplnění, protože formát `.yuv` neobsahuje hlavičku.
4. U metody **A-SAMVP** se používá pevná velikost GOP = 8 (spolu s `--AMP=0`); počet snímků je vhodné volit jako násobek 8 (jinak aplikace zobrazí upozornění).
5. Zadejte tajnou zprávu přímo do textového pole nebo nahrajte soubor `.txt` (maximálně 10 MB).
6. Klikněte na **Potvrdit**. Běh lze sledovat ve **Výstupu procesu** a kdykoli přerušit tlačítkem **Zrušit**.

Výstupní bitový tok `stego_output_dh*.bin` a rekonstruovaná sekvence `rec_dh*.yuv` se uloží do `gui/data/outputs/`.

### Dekódování zprávy (Dekódovat)

1. Vyberte stejnou metodu jako při kódování.
2. Tlačítkem **Vybrat stego-video** načtěte soubor bitového toku (`.bin`, `.hevc` nebo `.265`, maximálně 2 GB).
3. Podle potřeby ponechte zaškrtnutou volbu **Uložit dekódovanou zprávu jako textový soubor**.
4. Klikněte na **Potvrdit**. Náhled zprávy se zobrazí ve **Výstupu procesu** a dekódovaná sekvence `rec_decoded_dh*.yuv` se uloží do `gui/data/outputs/`.

Pro správné obnovení zprávy je nutné zvolit stejnou metodu jako při vkládání.

### Vyhodnocení metrik (`metrics.py`)

Pro výpočet **PSNR_dec**, **SSIM_dec** (na jasové složce Y), **BER** (nad společným přeneseným prefixem zprávy, volitelně s `--extracted-bits` bez nulového zarovnání neúplného bajtu) a relativního nárůstu datového toku **BIR** vůči referenčnímu *coveru* (`--cover`) slouží skript `gui/metrics.py` spouštěný ze složky `gui/` (přehled přepínačů vypíše `python metrics.py --help`).


Při spuštění bez parametrů (`python metrics.py`) se skript pokusí nejnovější soubory v `data/outputs/` spárovat automaticky a u chybějících podkladů vypíše `nedostupné`.