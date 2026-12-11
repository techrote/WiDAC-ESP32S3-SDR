#!/usr/bin/env python3
"""Optional desktop front end for WiDAC's offline recording evaluator."""
from __future__ import annotations
import datetime
import json
import queue
import sys
import threading
import webbrowser
from pathlib import Path
import evaluate_recordings as evaluator

def launch(smoke=False):
    import tkinter as tk
    from tkinter import filedialog, messagebox, ttk
    root = tk.Tk()
    root.title("WiDAC — recording comparison")
    root.geometry("820x560")
    root.minsize(710, 510)
    root.columnconfigure(0, weight=1)
    frame = ttk.Frame(root, padding=24)
    frame.grid(sticky="nsew")
    frame.columnconfigure(1, weight=1)
    ttk.Label(frame, text="WiDAC recording comparison", font=("Segoe UI", 19)).grid(row=0, column=0, columnspan=3, sticky="w")
    ttk.Label(frame, text="Choose existing files. Analysis keeps the full recording, including startup.", wraplength=740).grid(row=1, column=0, columnspan=3, sticky="w", pady=(6, 18))
    kind = tk.StringVar(value="Recording")
    mode = ttk.Combobox(frame, textvariable=kind, state="readonly", values=("Recording", "Trial receipt", "Lifecycle series", "Comparison manifest"))
    ttk.Label(frame, text="Analysis").grid(row=2, column=0, sticky="w", padx=(0, 12))
    mode.grid(row=2, column=1, columnspan=2, sticky="ew", pady=5)
    input_path, reference, trial, tone = (tk.StringVar() for _ in range(4))
    destination = tk.StringVar(value=str(Path.home() / "Documents" / "WiDAC-results"))
    entries = []
    def field(row, label, variable, filetypes=None, folder=False):
        ttk.Label(frame, text=label).grid(row=row, column=0, sticky="w", padx=(0, 12))
        entry = ttk.Entry(frame, textvariable=variable)
        entry.grid(row=row, column=1, sticky="ew", pady=5)
        entries.append(entry)
        if filetypes or folder:
            def browse():
                value = filedialog.askdirectory(parent=root) if folder else filedialog.askopenfilename(parent=root, filetypes=filetypes)
                if value:
                    variable.set(value)
            ttk.Button(frame, text="Browse…", command=browse).grid(row=row, column=2, padx=(8, 0))
    field(3, "Input file", input_path, (("Audio or evidence", "*.wav *.json"), ("All files", "*.*")))
    field(4, "Reference WAV (optional)", reference, (("PCM recording", "*.wav"),))
    field(5, "Trial receipt (optional)", trial, (("JSON evidence", "*.json"),))
    field(6, "Known tone Hz (optional)", tone)
    field(7, "Results folder", destination, folder=True)
    ttk.Label(frame, text="Reference, trial and tone fields apply to Recording. Use a comparison manifest for matched candidates and calibrated latency observations.", wraplength=735).grid(row=8, column=0, columnspan=3, sticky="w", pady=(10, 12))
    status = tk.StringVar(value="Ready. No audio, HID or serial device is opened.")
    ttk.Label(frame, textvariable=status, wraplength=735).grid(row=10, column=0, columnspan=3, sticky="w", pady=12)
    progress = ttk.Progressbar(frame, mode="indeterminate")
    progress.grid(row=11, column=0, columnspan=3, sticky="ew", pady=6)
    ttk.Label(frame, text="Experimental / Draft / HOLD. Original trial verdicts remain authoritative; successful analysis is not physical acceptance.", wraplength=735).grid(row=12, column=0, columnspan=3, sticky="w", pady=(15, 0))
    mailbox = queue.Queue()
    active = [False]
    def work(config):
        try:
            mode_name, source, ref, receipt, frequency, output_root = config
            source = Path(source)
            if mode_name == "Recording":
                report = evaluator.recording(source, Path(ref) if ref else None, Path(receipt) if receipt else None, float(frequency) if frequency else None)
            elif mode_name == "Trial receipt":
                report = {"schema": "widac-recording-evaluation-v1", "physical_acceptance": "HOLD", "trial": evaluator.trial_summary(source)}
            elif mode_name == "Lifecycle series":
                report = evaluator.evaluate_series(source)
            else:
                report = evaluator.compare(source)
            # Every run gets a new directory; originals and prior reports stay intact.
            stamp = datetime.datetime.now(datetime.timezone.utc).strftime("%Y%m%dT%H%M%S%fZ")
            folder = Path(output_root) / ("WiDAC-" + stamp)
            folder.mkdir(parents=True, exist_ok=False)
            (folder / "report.json").write_text(json.dumps(report, indent=2, allow_nan=False) + "\n", encoding="utf-8")
            evaluator.write_html(report, folder / "report.html")
            mailbox.put(("done", folder, evaluator.adverse(report)))
        except Exception as exc:
            mailbox.put(("error", str(exc)))
    def start():
        if active[0]:
            return
        if not input_path.get().strip() or not destination.get().strip():
            messagebox.showerror("Select evidence", "Choose an input file and results folder.", parent=root)
            return
        active[0] = True
        button.configure(state="disabled")
        progress.start()
        status.set("Analysing the complete input. Longer recordings can take several minutes.")
        config = (kind.get(), input_path.get().strip(), reference.get().strip(), trial.get().strip(), tone.get().strip(), destination.get().strip())
        threading.Thread(target=work, args=(config,), daemon=True).start()
    button = ttk.Button(frame, text="Analyse files", command=start)
    button.grid(row=9, column=1, sticky="e")
    def poll():
        try:
            result = mailbox.get_nowait()
        except queue.Empty:
            root.after(150, poll)
            return
        active[0] = False
        progress.stop()
        button.configure(state="normal")
        if result[0] == "error":
            status.set("Analysis could not finish. Input files were preserved.")
            messagebox.showerror("Analysis error", result[1], parent=root)
        else:
            status.set(("Analysis complete. Original adverse findings are retained. " if result[2] else "Analysis complete. Physical acceptance remains HOLD. ") + str(result[1]))
            webbrowser.open((result[1] / "report.html").resolve().as_uri())
        root.after(150, poll)
    def close():
        if active[0] and not messagebox.askyesno("Analysis running", "Close the evaluator and stop the current analysis?", parent=root):
            return
        root.destroy()
    root.protocol("WM_DELETE_WINDOW", close)
    if smoke:
        root.withdraw()
        root.update_idletasks()
        root.update()
        root.destroy()
        print(json.dumps({"gui_import_widgets_and_event_loop": "PASS", "hardware_execution": False}))
        return 0
    root.after(150, poll)
    root.mainloop()
    return 0

if __name__ == "__main__":
    if sys.argv[1:] == ["--self-test-gui"]:
        raise SystemExit(launch(smoke=True))
    if sys.argv[1:]:
        raise SystemExit(evaluator.main())
    raise SystemExit(launch())
