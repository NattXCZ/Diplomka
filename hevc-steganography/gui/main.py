"""
Grafické uživatelské rozhraní (GUI) pro aplikaci HEVC steganografických metod.

Spouštění: python main.py
"""

import re
import shutil
import threading
import tempfile
import os
import tkinter as tk
from datetime import datetime
from pathlib import Path
from tkinter import filedialog, font as tkfont, messagebox, scrolledtext, ttk

import config
import hm_runner
from methods_info import METHOD_DESCRIPTIONS, METHOD_NAMES, hm_method_id


# Filtry souborů pro dialogová okna výběru videa a textové zprávy
YUV_FILETYPES = [
    ("YUV video", "*.yuv"),
    ("Všechny soubory", "*.*"),
]

BITSTREAM_FILETYPES = [
    ("Stego bitstream", "*.bin *.hevc *.265"),
    ("Všechny soubory", "*.*"),
]

TXT_FILETYPES = [
    ("Textové soubory", "*.txt"),
    ("Všechny soubory", "*.*"),
]

# Limity pro validaci vstupních parametrů 
MIN_DIM = 16
MAX_DIM = 7680
MAX_FPS = 300
MAX_FRAMES = 100000
QP_MIN, QP_MAX = 0, 51
MAX_PAYLOAD_BYTES = 10 * 1024 * 1024
MAX_BITSTREAM_BYTES = 2 * 1024 * 1024 * 1024
MAX_LOG_CHARS = 500_000


def validate_positive_int(raw_value, field_label, min_val=1, max_val=None, multiple_of=None):
    """
    Ověří, zda textový vstup představuje celé číslo v zadaném rozsahu a dělitelnosti.

    V případě neplatného vstupu vyvolá výjimku ValueError s popisem chyby.
    """
    text = (raw_value or "").strip()

    if not text:
        raise ValueError(f"Pole „{field_label}“ je povinné.")

    if not re.fullmatch(r"-?\d+", text):
        raise ValueError(
            f"Pole „{field_label}“ musí být celé číslo (zadáno: „{text}“)."
        )

    value = int(text)

    if value < min_val:
        raise ValueError(
            f"Pole „{field_label}“ musí být alespoň {min_val} (zadáno: {value})."
        )

    if max_val is not None and value > max_val:
        raise ValueError(
            f"Pole „{field_label}“ nesmí přesáhnout {max_val} (zadáno: {value})."
        )

    if multiple_of is not None and value % multiple_of != 0:
        raise ValueError(
            f"Pole „{field_label}“ musí být násobkem {multiple_of} "
            f"(pro YUV 4:2:0 musí být rozměry sudé) — zadáno: {value}."
        )

    return value


class App(tk.Tk):
    """Hlavní okno aplikace spravující jednotlivé obrazovky."""

    def __init__(self):
        super().__init__()

        self.title("HEVC steganografické metody")
        self.minsize(760, 760)
        self.geometry("900x880")
        self._configure_fonts()

        # Vytvoření pracovních adresářů pro vstupní videa, zprávy a výstupy
        for d in (config.VIDEOS_DIR, config.PAYLOADS_DIR, config.OUTPUTS_DIR):
            d.mkdir(parents=True, exist_ok=True)

        self._busy = False
        self._closing = False
        self.protocol("WM_DELETE_WINDOW", self._on_close)

        container = ttk.Frame(self, padding=12)
        container.pack(fill=tk.BOTH, expand=True)
        container.grid_rowconfigure(0, weight=1)
        container.grid_columnconfigure(0, weight=1)


        self.frames = {}

        for name, cls in (
            ("menu", MenuFrame),
            ("encode", EncodeFrame),
            ("decode", DecodeFrame),
            ("methods", MethodsFrame),
        ):
            frame = cls(container, self)
            self.frames[name] = frame
            frame.grid(row=0, column=0, sticky="nsew")

        self.show("menu")

    def _configure_fonts(self):
        """Nastaví větší, čitelné písmo pro všechny prvky GUI."""
        for name, size, weight in (
            ("TkDefaultFont", 12, "normal"),
            ("TkTextFont", 12, "normal"),
            ("TkFixedFont", 11, "normal"),
            ("TkMenuFont", 12, "normal"),
            ("TkHeadingFont", 13, "bold"),
        ):
            try:
                f = tkfont.nametofont(name)
                f.configure(size=size, weight=weight)
            except tk.TclError:
                pass

        self.option_add("*TCombobox*Listbox.font", ("Segoe UI", 12))
        style = ttk.Style(self)
        style.configure(".", font=("Segoe UI", 12))
        style.configure("TLabelframe.Label", font=("Segoe UI", 12, "bold"))
        style.configure("TButton", padding=(10, 6))
        style.configure("TEntry", padding=4)
        style.configure("TCombobox", padding=4)

    def show(self, name):
        """Zobrazí zvolenou obrazovku v popředí hlavního okna."""
        self.frames[name].tkraise()

    def set_busy(self, busy):
        """Nastaví příznak probíhajícího výpočtu."""
        self._busy = busy

    def _on_close(self):
        """Při zavírání okna nejprve požádá běžící proces o ukončení."""
        if self._busy:
            if not messagebox.askyesno(
                "Probíhá výpočet",
                "Výpočet stále běží. Chcete jej zrušit a po ukončení zavřít aplikaci?"
            ):
                return
            self._closing = True
            for frame in self.frames.values():
                cancel = getattr(frame, "_cancel", None)
                if cancel is not None:
                    cancel.set()
            self.after(100, self._wait_for_workers)
        else:
            self.destroy()

    def _wait_for_workers(self):
        """Nechá doběhnout pracovní vlákna a až poté zavře hlavní okno."""
        if self._busy:
            self.after(100, self._wait_for_workers)
        else:
            self.destroy()


class MenuFrame(ttk.Frame):
    """Úvodní obrazovka s rozcestníkem pro kódování, dekódování a přehled metod."""

    def __init__(self, parent, app):
        super().__init__(parent)
        self.app = app

        ttk.Label(
            self,
            text="HEVC steganografické metody",
            font=("", 20, "bold")
        ).pack(pady=(40, 4))

        ttk.Label(
            self,
            text="DCT/DST  *  IPM  *  A-SAMVP"
        ).pack(pady=(0, 32))

        row = ttk.Frame(self)
        row.pack(pady=8)

        ttk.Button(
            row,
            text="Kódovat",
            width=20,
            command=lambda: app.show("encode")
        ).pack(side=tk.LEFT, padx=8, ipady=12)

        ttk.Button(
            row,
            text="Dekódovat",
            width=20,
            command=lambda: app.show("decode")
        ).pack(side=tk.LEFT, padx=8, ipady=12)

        ttk.Button(
            self,
            text="Informace o metodách",
            width=28,
            command=lambda: app.show("methods")
        ).pack(pady=24)


class EncodeFrame(ttk.Frame):
    """Obrazovka pro vložení tajné zprávy do vstupní videosekvence YUV."""

    def __init__(self, parent, app):
        super().__init__(parent)

        self.app = app
        self._cancel = threading.Event()

        # Řídicí proměnné formulářových prvků
        self.method_var = tk.StringVar(value=METHOD_NAMES[0])
        self.video_var = tk.StringVar()
        self.msg_mode = tk.StringVar(value="text")
        self.txt_path_var = tk.StringVar()
        self.status_var = tk.StringVar(value="")
        self.width_var = tk.StringVar(value="352")
        self.height_var = tk.StringVar(value="288")
        self.fps_var = tk.StringVar(value="30")
        self.frames_var = tk.StringVar(value="48")
        self.qp_var = tk.StringVar(value="32")

        ttk.Label(
            self,
            text="Kódovat",
            font=("", 16, "bold")
        ).pack(anchor=tk.W, pady=(0, 8))

        # Výběr steganografické metody
        method_box = ttk.LabelFrame(self, text="Steganografická metoda", padding=8)
        method_box.pack(fill=tk.X, pady=4)

        self.method_cb = ttk.Combobox(
            method_box,
            textvariable=self.method_var,
            values=METHOD_NAMES,
            state="readonly",
        )
        self.method_cb.pack(fill=tk.X)
        self.method_cb.current(0)

        # Výběr vstupního souboru YUV
        video_box = ttk.LabelFrame(self, text="Video (YUV)", padding=8)
        video_box.pack(fill=tk.X, pady=4)

        ttk.Entry(
            video_box,
            textvariable=self.video_var,
            state="readonly"
        ).pack(side=tk.LEFT, fill=tk.X, expand=True, padx=(0, 8))

        ttk.Button(
            video_box,
            text="Vybrat video",
            command=self._pick_video
        ).pack(side=tk.RIGHT)

        # Parametry videosekvence a kvantizace
        params = ttk.LabelFrame(self, text="Parametry videa", padding=8)
        params.pack(fill=tk.X, pady=4)

        self._param_entry(params, "Šířka", self.width_var, 0)
        self._param_entry(params, "Výška", self.height_var, 1)
        self._param_entry(params, "FPS", self.fps_var, 2)
        self._param_entry(params, "Snímky", self.frames_var, 3)
        self._param_entry(params, "QP", self.qp_var, 4)

        # Zadání tajné zprávy (přímý text nebo výběr .txt souboru)
        msg_box = ttk.LabelFrame(self, text="Zpráva", padding=8)
        msg_box.pack(fill=tk.BOTH, expand=True, pady=4)

        mode_row = ttk.Frame(msg_box)
        mode_row.pack(fill=tk.X, pady=(0, 6))

        ttk.Radiobutton(
            mode_row,
            text="Zadat text",
            variable=self.msg_mode,
            value="text",
            command=self._toggle_msg
        ).pack(side=tk.LEFT, padx=(0, 12))

        ttk.Radiobutton(
            mode_row,
            text="Nahrát .txt soubor",
            variable=self.msg_mode,
            value="file",
            command=self._toggle_msg
        ).pack(side=tk.LEFT)

        self.text_frame = ttk.Frame(msg_box)

        self.msg_text = tk.Text(self.text_frame, height=5, wrap=tk.WORD)
        self.msg_text.pack(fill=tk.BOTH, expand=True)

        self._placeholder = "Zadejte tajnou zprávu k vložení…"
        self._ph_active = True

        self.msg_text.insert("1.0", self._placeholder)
        self.msg_text.bind("<FocusIn>", self._clear_placeholder)
        self.msg_text.bind("<FocusOut>", self._restore_placeholder)

        self.file_frame = ttk.Frame(msg_box)

        ttk.Entry(
            self.file_frame,
            textvariable=self.txt_path_var,
            state="readonly"
        ).pack(side=tk.LEFT, fill=tk.X, expand=True, padx=(0, 8))

        ttk.Button(
            self.file_frame,
            text="Vybrat .txt soubor",
            command=self._pick_txt
        ).pack(side=tk.RIGHT)

        self.text_frame.pack(fill=tk.BOTH, expand=True)

        # Indikátor průběhu a výstupní konzole procesu HM
        self.progress = ttk.Progressbar(self, mode="indeterminate")
        self.progress.pack(fill=tk.X, pady=4)

        ttk.Label(
            self,
            textvariable=self.status_var
        ).pack(anchor=tk.W)

        log_box = ttk.LabelFrame(self, text="Výstup procesu", padding=4)
        log_box.pack(fill=tk.BOTH, expand=True, pady=4)

        self.log = scrolledtext.ScrolledText(
            log_box,
            height=6,
            state=tk.DISABLED,
            wrap=tk.WORD
        )
        self.log.pack(fill=tk.BOTH, expand=True)

        # Ovládací tlačítka ve spodní liště
        actions = ttk.Frame(self)
        actions.pack(fill=tk.X, pady=8)

        self.btn_back = ttk.Button(
            actions,
            text="Zpět",
            command=self._on_back
        )
        self.btn_back.pack(side=tk.LEFT)

        self.btn_cancel = ttk.Button(
            actions,
            text="Zrušit",
            command=self._cancel_run,
            state=tk.DISABLED
        )
        self.btn_cancel.pack(side=tk.RIGHT, padx=(0, 8))

        self.btn_ok = ttk.Button(
            actions,
            text="Potvrdit",
            command=self._confirm
        )
        self.btn_ok.pack(side=tk.RIGHT)

    def _param_entry(self, parent, label, var, col):
        """Vytvoří popisek a vstupní pole pro jeden číselný parametr videa."""
        cell = ttk.Frame(parent)
        cell.grid(row=0, column=col, padx=6)

        ttk.Label(cell, text=label).pack(anchor=tk.W)
        ttk.Entry(cell, textvariable=var, width=8).pack()

    def reset(self):
        """Obnoví výchozí hodnoty všech polí a vymaže protokol výstupu při návratu do menu."""
        self.video_var.set("")
        self.width_var.set("352")
        self.height_var.set("288")
        self.fps_var.set("30")
        self.frames_var.set("48")
        self.qp_var.set("32")
        self.txt_path_var.set("")
        self.msg_mode.set("text")

        self._toggle_msg()

        self.msg_text.delete("1.0", tk.END)
        self.msg_text.insert("1.0", self._placeholder)
        self._ph_active = True

        self.status_var.set("")
        self.progress.stop()

        self.log.configure(state=tk.NORMAL)
        self.log.delete("1.0", tk.END)
        self.log.configure(state=tk.DISABLED)

        self.method_cb.current(0)
        self.method_var.set(METHOD_NAMES[0])

    def _on_back(self):
        """Vyčistí formulář a vrátí uživatele na úvodní obrazovku."""
        self.reset()
        self.app.show("menu")

    def _toggle_msg(self):
        """Přepíná mezi textovým polem pro přímé zadání zprávy a výběrem souboru .txt."""
        if self.msg_mode.get() == "text":
            self.file_frame.pack_forget()
            self.text_frame.pack(fill=tk.BOTH, expand=True)
        else:
            self.text_frame.pack_forget()
            self.file_frame.pack(fill=tk.X)

    def _clear_placeholder(self, _event=None):
        """Odstraní zástupný text při kliknutí do textového pole."""
        if self._ph_active:
            self.msg_text.delete("1.0", tk.END)
            self._ph_active = False

    def _restore_placeholder(self, _event=None):
        """Vrátí zástupný text, pokud uživatel opustil pole prázdné."""
        if not self.msg_text.get("1.0", "end-1c").strip():
            self.msg_text.insert("1.0", self._placeholder)
            self._ph_active = True

    def _pick_video(self):
        """Otevře dialog pro výběr videa a předvyplní odhadnuté rozlišení a FPS z názvu."""
        path = filedialog.askopenfilename(
            title="Vybrat video",
            initialdir=str(config.VIDEOS_DIR),
            filetypes=YUV_FILETYPES,
        )

        if path:
            self.video_var.set(path)
            guessed = hm_runner.guess_video_params(Path(path).name)

            if "wdt" in guessed:
                self.width_var.set(guessed["wdt"])

            if "hgt" in guessed:
                self.height_var.set(guessed["hgt"])

            if "fr" in guessed:
                self.fps_var.set(guessed["fr"])

    def _pick_txt(self):
        """Otevře dialog pro výběr textového souboru s tajnou zprávou."""
        path = filedialog.askopenfilename(
            title="Vybrat .txt soubor",
            initialdir=str(config.PAYLOADS_DIR),
            filetypes=TXT_FILETYPES,
        )

        if path:
            self.txt_path_var.set(path)

    def _append_log(self, text):
        """Přidá řádek textu do textového pole Výstup procesu."""
        self.log.configure(state=tk.NORMAL)
        self.log.insert(tk.END, text + "\n")
        self.log.see(tk.END)
        self.log.configure(state=tk.DISABLED)

    def _set_running(self, running):
        """Upraví stav ovládacích prvků a ukazatele průběhu podle běhu kodéru."""
        self.app.set_busy(running)

        self.btn_ok.configure(state=tk.DISABLED if running else tk.NORMAL)
        self.btn_back.configure(state=tk.DISABLED if running else tk.NORMAL)
        self.btn_cancel.configure(state=tk.NORMAL if running else tk.DISABLED)

        if running:
            self.status_var.set("Probíhá kódování…  (Zrušit ukončí TAppEncoder)")
            self.progress.start(12)
        else:
            self.status_var.set("")
            self.progress.stop()

    def _cancel_run(self):
        """Nastaví událost pro přerušení běžícího procesu TAppEncoder."""
        self._cancel.set()
        self.status_var.set("Ruším kódování…")

    def _confirm(self):
        """Zvaliduje vstupy, připraví soubor se zprávou a spustí kódování na pozadí."""
        if self.app._busy:
            return

        method_name = self.method_var.get()

        try:
            idx = METHOD_NAMES.index(method_name)
        except ValueError:
            messagebox.showerror("Chyba", "Vyberte steganografickou metodu.")
            return

        dh = hm_method_id(idx)

        if dh is None:
            messagebox.showerror("Chyba", "Vyberte DCT/DST, IPM nebo A-SAMVP.")
            return

        video = self.video_var.get().strip()

        if not video or not Path(video).is_file():
            messagebox.showerror("Chyba", "Vyberte existující video soubor.")
            return

        # Validace číselných parametrů videa
        try:
            # U formátu YUV 4:2:0 musí být šířka i výška sudá
            width = validate_positive_int(
                self.width_var.get(),
                "Šířka",
                min_val=MIN_DIM,
                max_val=MAX_DIM,
                multiple_of=2
            )

            height = validate_positive_int(
                self.height_var.get(),
                "Výška",
                min_val=MIN_DIM,
                max_val=MAX_DIM,
                multiple_of=2
            )

            fps = validate_positive_int(
                self.fps_var.get(),
                "FPS",
                min_val=1,
                max_val=MAX_FPS
            )

            frames = validate_positive_int(
                self.frames_var.get(),
                "Snímky",
                min_val=1,
                max_val=MAX_FRAMES
            )

            qp = validate_positive_int(
                self.qp_var.get(),
                "QP",
                min_val=QP_MIN,
                max_val=QP_MAX
            )

        except ValueError as exc:
            messagebox.showerror("Neplatné parametry videa", str(exc))
            return

        # Kontrola počtu snímků pro metodu M3c (pevné GOP = 8)
        if dh == 3 and frames % 8 != 0:
            if not messagebox.askokcancel(
                "Počet snímků",
                f"Počet snímků ({frames}) není násobek GOP (8).\n"
                "A-SAMVP pak může extrahovat jen část zprávy.\nPokračovat?",
            ):
                return

        # Příprava vstupního souboru se zprávou
        is_temp_payload = self.msg_mode.get() == "text"

        if is_temp_payload:
            text = "" if self._ph_active else self.msg_text.get("1.0", "end-1c").strip()

            if not text:
                messagebox.showerror("Chyba", "Zadejte neprázdnou tajnou zprávu.")
                return

            if len(text.encode("utf-8")) > MAX_PAYLOAD_BYTES:
                messagebox.showerror(
                    "Příliš velká zpráva",
                    f"Zpráva může mít maximálně {MAX_PAYLOAD_BYTES // (1024 * 1024)} MB."
                )
                return

            config.PAYLOADS_DIR.mkdir(parents=True, exist_ok=True)
            fd, temp_name = tempfile.mkstemp(
                prefix="payload_", suffix=".txt", dir=str(config.PAYLOADS_DIR)
            )
            payload_path = Path(temp_name)
            try:
                with os.fdopen(fd, "w", encoding="utf-8") as temp_file:
                    temp_file.write(text)
            except Exception:
                payload_path.unlink(missing_ok=True)
                raise

        else:
            src = self.txt_path_var.get().strip()

            if not src or not Path(src).is_file():
                messagebox.showerror("Chyba", "Vyberte existující .txt soubor se zprávou.")
                return

            payload_path = Path(src)
            try:
                if payload_path.stat().st_size > MAX_PAYLOAD_BYTES:
                    raise ValueError(
                        f"Soubor se zprávou může mít maximálně {MAX_PAYLOAD_BYTES // (1024 * 1024)} MB."
                    )
            except OSError as exc:
                messagebox.showerror("Chyba souboru", str(exc))
                return
            except ValueError as exc:
                messagebox.showerror("Příliš velká zpráva", str(exc))
                return

        self._cancel.clear()
        self._set_running(True)

        self._append_log(
            f"--- Kódování: {method_name} (-dh {dh}, {frames} snímků) ---"
        )

        def worker():
            """Spouští kodér v pracovním vlákně a po dokončení předá výsledek do GUI vlákna."""
            try:
                code, out, err = hm_runner.run_encode(
                    Path(video),
                    payload_path,
                    dh,
                    width,
                    height,
                    fps,
                    frames,
                    qp,
                    cancel_event=self._cancel,
                )

                self.after(0, lambda: self._done(code, out, err))

            except Exception as exc:
                self.after(0, lambda e=exc: self._fail(e))

            finally:
                if is_temp_payload:
                    try:
                        payload_path.unlink(missing_ok=True)
                    except OSError:
                        pass

        threading.Thread(target=worker, daemon=True).start()

    def _done(self, code, out, err):
        """Zpracuje ukončení procesu kodéru a informuje uživatele o výsledku."""
        self._set_running(False)

        if out:
            self._append_log(out.rstrip())

        if err:
            self._append_log(err.rstrip())

        if code == hm_runner.CANCELLED_EXIT_CODE:
            messagebox.showinfo("Zrušeno", "Kódování bylo zrušeno.")

        elif code == 0:
            messagebox.showinfo(
                "Hotovo",
                "Kódování úspěšně dokončeno.\nVýstup je ve složce data/outputs."
            )

        else:
            messagebox.showerror(
                "Chyba procesu",
                f"Proces skončil s kódem {code}.\nPodrobnosti jsou ve výstupu procesu.",
            )

    def _fail(self, exc):
        """Zpracuje neočekávanou výjimku při spouštění kodéru."""
        self._set_running(False)
        self._append_log(str(exc))
        messagebox.showerror("Chyba", str(exc))


class DecodeFrame(ttk.Frame):
    """Obrazovka pro dekódování bitového toku a extrakci tajné zprávy."""

    def __init__(self, parent, app):
        super().__init__(parent)

        self.app = app
        self._cancel = threading.Event()

        self.method_var = tk.StringVar(value=METHOD_NAMES[0])
        self.stego_var = tk.StringVar()
        self.save_file_var = tk.BooleanVar(value=True)
        self.status_var = tk.StringVar(value="")

        ttk.Label(
            self,
            text="Dekódovat",
            font=("", 16, "bold")
        ).pack(anchor=tk.W, pady=(0, 8))

        # Výběr steganografické metody
        method_box = ttk.LabelFrame(self, text="Steganografická metoda", padding=8)
        method_box.pack(fill=tk.X, pady=4)

        self.method_cb = ttk.Combobox(
            method_box,
            textvariable=self.method_var,
            values=METHOD_NAMES,
            state="readonly",
        )
        self.method_cb.pack(fill=tk.X)
        self.method_cb.current(0)

        # Výběr komprimovaného stego bitového toku
        stego_box = ttk.LabelFrame(self, text="Stego-video", padding=8)
        stego_box.pack(fill=tk.X, pady=4)

        ttk.Entry(
            stego_box,
            textvariable=self.stego_var,
            state="readonly"
        ).pack(side=tk.LEFT, fill=tk.X, expand=True, padx=(0, 8))

        ttk.Button(
            stego_box,
            text="Vybrat stego-video",
            command=self._pick_stego
        ).pack(side=tk.RIGHT)

        # Možnost trvalého uložení extrahované zprávy na disk
        opts = ttk.LabelFrame(self, text="Možnosti", padding=8)
        opts.pack(fill=tk.X, pady=4)

        ttk.Checkbutton(
            opts,
            text="Uložit dekódovanou zprávu jako textový soubor",
            variable=self.save_file_var,
        ).pack(anchor=tk.W)

        self.progress = ttk.Progressbar(self, mode="indeterminate")
        self.progress.pack(fill=tk.X, pady=4)

        ttk.Label(
            self,
            textvariable=self.status_var
        ).pack(anchor=tk.W)

        log_box = ttk.LabelFrame(self, text="Výstup procesu", padding=4)
        log_box.pack(fill=tk.BOTH, expand=True, pady=4)

        self.log = scrolledtext.ScrolledText(
            log_box,
            height=8,
            state=tk.DISABLED,
            wrap=tk.WORD
        )
        self.log.pack(fill=tk.BOTH, expand=True)

        actions = ttk.Frame(self)
        actions.pack(fill=tk.X, pady=8)

        self.btn_back = ttk.Button(
            actions,
            text="Zpět",
            command=self._on_back
        )
        self.btn_back.pack(side=tk.LEFT)

        self.btn_cancel = ttk.Button(
            actions,
            text="Zrušit",
            command=self._cancel_run,
            state=tk.DISABLED
        )
        self.btn_cancel.pack(side=tk.RIGHT, padx=(0, 8))

        self.btn_ok = ttk.Button(
            actions,
            text="Potvrdit",
            command=self._confirm
        )
        self.btn_ok.pack(side=tk.RIGHT)

    def reset(self):
        """Obnoví výchozí stav obrazovky dekódování."""
        self.stego_var.set("")
        self.save_file_var.set(True)
        self.status_var.set("")
        self.progress.stop()

        self.log.configure(state=tk.NORMAL)
        self.log.delete("1.0", tk.END)
        self.log.configure(state=tk.DISABLED)

        self.method_cb.current(0)
        self.method_var.set(METHOD_NAMES[0])

    def _on_back(self):
        """Vyčistí pole a vrátí uživatele do hlavního menu."""
        self.reset()
        self.app.show("menu")

    def _pick_stego(self):
        """Otevře dialog pro výběr souboru se stego bitovým tokem."""
        path = filedialog.askopenfilename(
            title="Vybrat stego-video",
            initialdir=str(config.OUTPUTS_DIR),
            filetypes=BITSTREAM_FILETYPES,
        )

        if path:
            self.stego_var.set(path)

    def _append_log(self, text):
        """Přidá řádek do logu výstupu dekodéru."""
        self.log.configure(state=tk.NORMAL)
        self.log.insert(tk.END, text + "\n")
        self.log.see(tk.END)
        self.log.configure(state=tk.DISABLED)

    def _set_running(self, running):
        """Upraví stav ovládacích prvků během běhu procesu TAppDecoder."""
        self.app.set_busy(running)

        self.btn_ok.configure(state=tk.DISABLED if running else tk.NORMAL)
        self.btn_back.configure(state=tk.DISABLED if running else tk.NORMAL)
        self.btn_cancel.configure(state=tk.NORMAL if running else tk.DISABLED)

        if running:
            self.status_var.set("Probíhá dekódování…  (Zrušit ukončí TAppDecoder)")
            self.progress.start(12)
        else:
            self.status_var.set("")
            self.progress.stop()

    def _cancel_run(self):
        """Pošle signál pro přerušení běžícího dekodéru."""
        self._cancel.set()
        self.status_var.set("Ruším dekódování…")

    def _confirm(self):
        """Ověří vstupy a spustí extrakci zprávy pomocí TAppDecoder."""
        if self.app._busy:
            return

        method_name = self.method_var.get()

        try:
            idx = METHOD_NAMES.index(method_name)
        except ValueError:
            messagebox.showerror("Chyba", "Vyberte steganografickou metodu.")
            return

        dh = hm_method_id(idx)

        if dh is None:
            messagebox.showerror("Chyba", "Vyberte DCT/DST, IPM nebo A-SAMVP.")
            return

        stego = self.stego_var.get().strip()

        if not stego or not Path(stego).is_file():
            messagebox.showerror("Chyba", "Vyberte existující stego-video.")
            return
        try:
            if Path(stego).stat().st_size > MAX_BITSTREAM_BYTES:
                raise ValueError(
                    f"Bitstream může mít maximálně {MAX_BITSTREAM_BYTES // (1024 * 1024)} MB."
                )
        except OSError as exc:
            messagebox.showerror("Chyba souboru", str(exc))
            return
        except ValueError as exc:
            messagebox.showerror("Příliš velký soubor", str(exc))
            return

        # Dočasný výstupní soubor
        config.OUTPUTS_DIR.mkdir(parents=True, exist_ok=True)

        fd, temp_name = tempfile.mkstemp(
            prefix="temp_extracted_", suffix=".txt", dir=str(config.OUTPUTS_DIR)
        )
        os.close(fd)
        temp_out = Path(temp_name)

        self._cancel.clear()
        self._set_running(True)

        self._append_log(
            f"--- Dekódování: {method_name} (-dh {dh}) ---"
        )

        def worker():
            """Spouští dekodér na pozadí a předává výsledek do hlavního vlákna GUI."""
            try:
                code, out, err = hm_runner.run_decode(
                    Path(stego),
                    dh,
                    cancel_event=self._cancel,
                    output_payload=temp_out,
                )

                self.after(
                    0,
                    lambda: self._done(code, out, err, temp_out)
                )

            except Exception as exc:
                self.after(
                    0,
                    lambda e=exc: self._fail(e, temp_out)
                )

        threading.Thread(target=worker, daemon=True).start()

    def _done(self, code, out, err, temp_out):
        """Zobrazí extrahovanou zprávu v logu a případně ji uloží do souboru."""
        self._set_running(False)

        if out:
            self._append_log(out.rstrip())

        if err:
            self._append_log(err.rstrip())

        if code == hm_runner.CANCELLED_EXIT_CODE:
            self._delete_temp(temp_out)
            messagebox.showinfo("Zrušeno", "Dekódování bylo zrušeno.")
            return

        if code != 0:
            self._delete_temp(temp_out)

            messagebox.showerror(
                "Chyba procesu",
                f"Proces skončil s kódem {code}.\nPodrobnosti jsou ve výstupu procesu.",
            )
            return

        msg = "Dekódování úspěšně dokončeno."

        if temp_out.is_file():
            try:
                if temp_out.stat().st_size > MAX_PAYLOAD_BYTES:
                    raise ValueError("Extrahovaná zpráva překročila povolenou velikost.")
                with temp_out.open("r", encoding="utf-8", errors="replace") as extracted:
                    preview = extracted.read(2000)

                if preview.strip():
                    self._append_log("--- Extrahovaná zpráva (náhled, max. 2000 znaků) ---")
                    self._append_log(preview)

            except (OSError, ValueError) as exc:
                self._delete_temp(temp_out)
                messagebox.showerror("Chyba při čtení zprávy", str(exc))
                return

        # Uložení zprávy přes dialog „Uložit jako“
        if self.save_file_var.get() and temp_out.is_file():
            save_to = filedialog.asksaveasfilename(
                title="Uložit dekódovanou zprávu",
                defaultextension=".txt",
                initialdir=str(config.OUTPUTS_DIR),
                initialfile=f"extracted_{datetime.now().strftime('%Y%m%d_%H%M%S')}.txt",
                filetypes=TXT_FILETYPES,
            )

            if save_to:
                try:
                    shutil.copy2(temp_out, save_to)
                    msg += f"\n\nZpráva byla uložena do:\n{save_to}"

                except OSError as exc:
                    self._delete_temp(temp_out)
                    messagebox.showerror(
                        "Chyba při ukládání",
                        f"Dekódovanou zprávu se nepodařilo uložit.\n\n{exc}"
                    )
                    return
            else:
                msg += "\n\nZpráva nebyla uložena."

        elif not self.save_file_var.get():
            msg += "\n\nZpráva nebyla uložena."

        self._delete_temp(temp_out)
        messagebox.showinfo("Hotovo", msg)

    def _delete_temp(self, temp_out):
        """Bezpečně odstraní dočasný soubor s extrahovanou zprávou."""
        if temp_out.is_file():
            try:
                temp_out.unlink()
            except OSError:
                pass

    def _fail(self, exc, temp_out=None):
        """Zpracuje chybu běhu dekodéru a uklidí dočasný soubor."""
        self._set_running(False)

        if temp_out is not None:
            self._delete_temp(temp_out)

        self._append_log(str(exc))
        messagebox.showerror("Chyba", str(exc))


class MethodsFrame(ttk.Frame):
    """Obrazovka se seznamem a odborným popisem implementovaných steganografických metod."""

    def __init__(self, parent, app):
        super().__init__(parent)

        ttk.Label(
            self,
            text="Implementované metody",
            font=("", 16, "bold")
        ).pack(anchor=tk.W, pady=(0, 8))

        body = ttk.Frame(self)
        body.pack(fill=tk.BOTH, expand=True)

        # Levý panel se seznamem metod
        left = ttk.Frame(body)
        left.pack(side=tk.LEFT, fill=tk.Y, padx=(0, 8))

        ttk.Label(left, text="Metody").pack(anchor=tk.W)

        self.listbox = tk.Listbox(
            left,
            width=36,
            height=16,
            exportselection=False
        )
        self.listbox.pack(fill=tk.Y, expand=True)

        for name in METHOD_NAMES:
            self.listbox.insert(tk.END, name)

        self.listbox.bind("<<ListboxSelect>>", self._on_select)
        self.listbox.selection_set(0)

        # Pravý panel s podrobným popisem vybrané metody
        right = ttk.Frame(body)
        right.pack(side=tk.LEFT, fill=tk.BOTH, expand=True)

        ttk.Label(right, text="Popis").pack(anchor=tk.W)

        self.desc = tk.Text(
            right,
            wrap=tk.WORD,
            state=tk.DISABLED,
            height=16
        )
        self.desc.pack(fill=tk.BOTH, expand=True)

        ttk.Button(
            self,
            text="Zpět",
            command=lambda: app.show("menu")
        ).pack(anchor=tk.W, pady=12)

        self._show_desc(0)

    def _on_select(self, _event=None):
        """Zobrazí popis metody vybrané uživatelem v levém seznamu."""
        sel = self.listbox.curselection()

        if sel:
            self._show_desc(sel[0])

    def _show_desc(self, idx):
        """Naplní textové pole názvem a charakteristikou metody na daném indexu."""
        info = METHOD_DESCRIPTIONS[idx]

        self.desc.configure(state=tk.NORMAL)
        self.desc.delete("1.0", tk.END)
        self.desc.insert(tk.END, info["title"] + "\n\n")
        self.desc.insert(tk.END, info["desc"])
        self.desc.configure(state=tk.DISABLED)


def main():
    """Vstupní bod aplikace: inicializuje a spustí hlavní smyčku GUI."""
    app = App()
    app.mainloop()


if __name__ == "__main__":
    main()
