# HEVC stego GUI

Grafické uživatelské rozhraní pro spouštění tří steganografických metod integrovaných do upraveného referenčního softwaru `HM-master`:

- **Metoda DCT/DST** (`-dh 1`) -- Chang et al. (transformační koeficienty, profil `all-intra`)
- **Metoda IPM** (`-dh 2`) -- Wang et al. (intra predikční módy, profil `all-intra`)
- **Metoda A-SAMVP** (`-dh 3`) -- Liu et al. (index kandidáta AMVP, profil `lowdelay P`)

## Spuštění aplikace

Vyžaduje **Python 3.10+** (včetně modulu `tkinter`). Pracovní složky `data/videos`, `data/payloads` a `data/outputs` se při prvním spuštění automaticky ověří či vytvoří. Ve složce `data/videos` jsou již připraveny testovací videosekvence ve formátu `.yuv` (4:2:0), případně si do ní můžete přidat vlastní.

```powershell
python -m venv .venv
.venv\Scripts\activate
pip install -r requirements.txt
python main.py
```

*(Pozn.: Pro běh samotného GUI stačí standardní knihovna Pythonu; balíčky z `requirements.txt` jsou potřeba pro výpočet metrik ve skriptu `metrics.py`.)*

Složka `data/origHM/` obsahuje referenční krycí videa (*cover*) zakódovaná bez vkládání zprávy (`-dh 0`), která se používají při výpočtu metrik `dPSNR` a `BIR` (přepínač `--cover`). Aplikace ji nevytváří ani nemění.

## Jak s aplikací pracovat

Po spuštění se otevře hlavní nabídka se třemi sekcemi:

1. **Kódovat (vložení zprávy do videa)**
   - Vyberte metodu, vstupní video `.yuv` a zkontrolujte jeho parametry (šířku, výšku, FPS, počet snímků a QP). Předvyplněné rozlišení z názvu souboru slouží jen jako nápověda, protože surový formát `.yuv` nemá hlavičku.
   - Zadejte tajnou zprávu přímo do textového pole nebo vyberte soubor `.txt`.
   - Po potvrzení se na pozadí spustí `TAppEncoder`. Výstupní zakódovaný bitový tok (`stego_output_dh*.bin`) a rekonstruované video (`rec_dh*.yuv`) se uloží do složky `data/outputs/`.

2. **Dekódovat (extrakce zprávy)**
   - Zvolte stejnou metodu, jaká byla použita při kódování, a vyberte vygenerovaný komprimovaný soubor (`.bin`, `.hevc` nebo `.265` -- nikoli původní `.yuv`).
   - Po spuštění `TAppDecoder` se dekódovaná videosekvence (`rec_decoded_dh*.yuv`) uloží do `data/outputs/`, náhled extrahované zprávy se vypíše přímo v okně aplikace a při zaškrtnuté volbě se uloží do zvoleného souboru `.txt`.

3. **Informace o metodách**
   - Stručný přehled principů jednotlivých metod a doporučených parametrů přímo v aplikaci.

Během kódování i dekódování lze výpočet přerušit tlačítkem **Zrušit**.

## Specifika metody A-SAMVP (GOP)

Metoda A-SAMVP využívá konfiguraci `encoder_lowdelay_P_main.cfg` s pevnou velikostí skupiny snímků **GOP = 8**:

- Počet kódovaných snímků volte jako násobek 8 (např. `8`, `16`, `24`, `48`, …).

## Nastavení cest a vyhodnocení metrik

- **Spustitelné soubory HM (`config.py`):** Cesty k programům `TAppEncoder` a `TAppDecoder` jsou definovány v `config.py`. Pokud je překládáte sami (postup viz `README.md` v kořenu projektu), zachovejte jejich umístění.

- **Výpočet metrik (`metrics.py`):** Skript pro příkazovou řádku, který vyhodnotí kvalitu dekódovaného stegovidea (`PSNR_dec`, `SSIM_dec`) vůči původnímu `.yuv`, chybovost `BER` nad společným přeneseným prefixem zprávy (volitelně s `--extracted-bits` bez nulového zarovnání neúplného bajtu), datový tok `Bitrate [kbps]` a relativní nárůst bitového toku (`Bitrate Increase [%]`) vůči referenčnímu *coveru* (`--cover`). Lze jej spustit bez argumentů (automaticky dohledá nejnovější výstupy v `data/outputs/`), nebo s explicitními parametry (`python metrics.py --help`), např.:

