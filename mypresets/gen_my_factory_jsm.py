#!/usr/bin/env python3
import os
import re
import zipfile
from pathlib import Path

# Configuration
PRESETS_DIR = Path(".")
OUTPUT_FILE = Path("../app/presets/factory500.h")
MAX_PATCHES = 240

CATEGORIES = [
    "Bass",               # 1
    "Pad",                # 2
    "Lead",               # 3
    "Keys",               # 4
    "Plucks",             # 5
    "Arp",                # 6
    "FX",                 # 7
    "Other",              # 8
    "Drums & Percussion", # 9
    "Strings",            # 10
    "Brass & Woodwinds",  # 11
    "Organ",              # 12
    "Vocal & Choir",      # 13
]
CATEGORY_TO_ID = {name: idx + 1 for idx, name in enumerate(CATEGORIES)}
DEFAULT_CATEGORY_ID = CATEGORY_TO_ID["Other"]

# Tables extraites d'app.js (oxo_synth2)
T_MIN = [0,1,0,0,0,0,0,0,0,-24,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,0,0,0,0,0,0,0,0,0,1,0,0,0,0,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,-1,-1,-1,-1,0,0,0,2,1,0,0,0,0]
T_MAX = [3,4,127,127,1,127,1,1,127,24,1,127,127,127,4,127,127,127,127,127,127,127,127,127,1,127,127,127,127,127,127,4,3,18,127,19,127,127,2,127,24,7,5,127,127,127,7,5,127,127,127,127,127,127,127,127,127,1,1,1,127,127,127,127,4,1,1,1,1,1,1,2,127,1,1,127,127,1,9,127,127,127,2,127,127,48,65535,65535,65535,65535,127,127,127,8,32,127,3,1,127]
T_DEF = [2,1,51,81,1,69,0,0,64,0,0,64,0,0,1,0,40,21,69,32,22,83,64,0,0,0,64,107,78,68,0,1,0,11,64,8,51,20,0,0,12,3,5,48,19,0,5,1,64,64,74,74,64,64,50,64,40,1,1,0,64,64,64,64,2,0,0,0,0,0,0,0,64,0,0,22,0,0,0,64,64,64,0,66,64,24,45057,44,45057,43,64,0,0,2,16,0,1,1,64]

LEGACY_TAB = [
    [0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,3,5,6,8,9,11,12,14,16,17,19,20,22,23,25,27,28,30,31,33,34,36,38,39,41,42,44,45,47,49,50,52,53,55,56,58,66,66,66,66,70,72,73,75,76,78,79,81,83,84,86,87,89,90,92,94,95,97,98,100,101,103,105,106,108,109,111,112,114,116,117,119,120,122,123,125,127,127,127,127,127,127,127,127,127,127,127,127,127,127,127,127,127,127,127,127,127,127,127,127,127,127],
    [0,1,3,6,9,12,15,17,20,22,24,26,28,30,31,33,34,35,37,38,39,40,41,42,43,44,45,46,47,48,48,49,50,51,51,52,53,53,54,55,55,56,56,57,57,58,58,59,59,60,60,61,61,62,62,63,63,64,64,64,65,65,66,66,67,68,69,69,70,71,72,73,74,74,75,76,77,78,79,79,80,81,82,83,83,84,85,86,87,88,88,89,90,91,92,93,93,94,95,96,97,98,99,100,101,102,102,103,104,105,106,108,109,110,111,112,113,114,115,117,118,119,120,122,123,125,126,127],
    [0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,4,6,8,10,12,14,16,18,20,21,23,25,26,28,29,30,32,33,34,35,37,38,39,40,41,42,43,45,46,47,48,49,50,51,52,52,53,54,55,56,57,58,59,60,61,62,62,63,64,65,66,67,68,68,69,70,71,72,73,74,74,75,76,77,78,79,80,81,81,82,83,84,85,86,87,88,89,90,91,92,93,94,95,96,97,98,99,100,101,102,103,104,105,106,108,109,110,111,112,114,115,116,117,119,120,121,123,124,125,127],
    [63,64,64,65,65,66,66,67,67,68,68,69,69,70,70,71,71,72,72,73,73,74,74,75,75,76,76,77,77,78,78,79,79,80,80,81,81,82,82,83,83,84,84,85,85,86,86,87,87,88,88,89,89,90,90,91,91,92,92,93,93,94,94,95,95,96,96,97,97,98,98,99,99,100,100,101,101,102,102,103,103,104,104,105,105,106,106,107,107,108,108,109,109,110,110,111,111,112,112,113,113,114,114,115,115,116,116,117,117,118,118,119,119,120,120,121,121,122,122,123,123,124,124,125,125,126,126,127],
    [0,4,9,13,17,20,23,26,28,31,33,35,37,39,41,42,44,46,47,49,50,52,53,55,56,57,58,60,61,62,63,64,65,66,67,69,70,71,72,72,73,74,75,76,77,78,79,80,81,81,82,83,84,85,85,86,87,88,88,89,90,91,91,92,93,93,94,95,96,96,97,97,98,99,99,100,101,101,102,103,103,104,104,105,105,106,107,107,108,108,109,109,110,111,111,112,112,113,113,114,114,115,115,116,116,117,117,118,118,119,119,120,120,121,121,122,122,123,123,123,124,124,125,125,126,126,127,127],
    [0,0,1,1,1,1,2,2,2,2,3,3,3,4,4,4,4,5,5,5,6,6,6,7,7,7,7,8,8,8,9,9,9,10,10,10,11,11,12,12,12,13,13,13,14,14,15,15,15,16,16,16,17,17,18,18,19,19,19,20,20,21,21,22,22,23,23,24,24,25,25,26,26,27,27,28,28,29,30,30,31,31,32,33,33,34,35,35,36,37,37,38,39,40,40,41,42,43,44,44,45,46,47,48,49,50,51,52,53,54,56,57,58,59,61,62,63,65,67,68,70,72,74,75,78,80,82,85],
    [0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13,14,14,15,15,16,16,17,17,18,18,19,19,20,20,21,21,22,22,23,23,24,24,25,25,26,26,27,27,28,28,29,29,30,30,31,31,32,32,33,33,34,34,35,35,36,36,37,37,38,38,39,39,40,40,41,41,42,42,43,43,44,44,45,45,46,46,47,47,48,48,49,49,50,50,51,51,52,52,53,53,54,54,55,55,56,56,57,57,58,58,59,59,60,60,61,61,62,62,63,63],
    [0,0,0,1,6,9,12,15,17,19,21,23,25,26,28,29,30,31,33,34,35,36,37,38,39,40,41,41,42,43,44,45,45,46,47,48,48,49,50,50,51,52,52,53,54,54,55,56,56,57,57,58,59,59,60,60,61,61,62,62,63,64,64,65,65,66,66,67,67,68,68,69,69,70,70,71,71,72,72,73,73,74,74,75,75,75,76,76,77,77,78,78,79,79,80,80,81,81,82,82,82,83,83,84,84,85,85,86,86,86,87,87,88,88,89,89,90,90,90,91,91,92,92,93,93,93,94,94],
    [9,10,10,11,11,12,13,13,14,14,15,16,16,17,18,18,19,20,21,21,22,23,24,24,25,26,27,28,28,29,30,31,32,33,33,34,35,36,37,38,39,40,41,42,43,44,45,46,47,48,49,50,51,52,53,54,55,56,57,58,60,61,62,63,64,65,66,67,68,69,70,71,72,73,74,75,76,77,78,79,80,81,82,83,84,85,86,87,88,89,90,91,92,93,94,95,96,97,98,99,100,101,102,103,104,105,106,107,108,109,110,111,112,113,114,115,116,117,118,119,120,121,122,123,124,125,126,127],
    [12,12,12,12,13,13,14,15,15,16,17,18,18,19,20,21,21,22,23,24,25,25,26,27,28,28,29,30,30,31,32,32,33,34,34,35,35,36,37,37,38,38,39,40,40,41,41,42,42,43,43,44,44,45,45,46,46,47,47,48,48,49,49,50,50,51,51,52,52,53,53,53,54,54,55,55,56,56,57,57,58,58,58,59,59,60,60,61,61,61,62,62,63,63,64,64,65,65,65,66,66,67,67,68,68,68,69,69,70,70,71,71,72,72,72,73,73,74,74,75,75,76,76,77,77,77,78,78],
    [64,64,64,64,64,64,64,64,64,64,64,64,64,64,64,64,64,64,64,64,64,64,64,64,64,64,64,64,64,64,64,64,64,64,64,64,64,64,64,64,64,64,64,64,64,64,64,64,64,64,64,64,64,64,64,64,64,64,64,64,64,64,64,64,64,64,64,64,64,64,64,64,64,64,64,64,64,64,64,64,64,64,64,64,64,64,64,64,64,64,64,64,64,64,64,64,64,64,64,64,64,64,64,64,64,64,64,64,64,64,64,64,64,64,64,64,64,64,64,64,64,64,64,64,64,64,64,6],
    [1,5,7,10,13,15,18,20,22,25,27,29,31,33,35,36,38,40,41,43,45,46,48,49,51,52,53,55,56,57,59,60,61,62,64,65,66,67,68,69,70,71,72,73,74,75,76,77,78,79,80,81,82,83,83,84,85,86,87,88,88,89,90,91,91,92,93,94,94,95,96,96,97,98,99,99,100,100,101,102,102,103,104,104,105,105,106,107,107,108,108,109,110,110,111,111,112,112,113,113,114,114,115,115,116,117,117,118,118,119,119,119,120,120,121,121,122,122,123,123,124,124,125,125,125,126,126,127],
    [1,7,12,16,21,25,28,32,35,38,41,44,47,50,52,55,57,59,62,64,66,68,70,72,73,75,77,79,80,82,83,85,86,88,89,91,92,93,95,96,97,98,100,101,102,103,104,105,106,107,108,109,110,111,112,113,114,115,116,117,118,119,120,121,121,122,123,124,125,126,126,127,127,127,127,127,127,127,127,127,127,127,127,127,127,127,127,127,127,127,127,127,127,127,127,127,127,127,127,127,127,127,127,127,127,127,127,127,127,127,127,127,127,127,127,127,127,127,127,127,127,127,127,127,127,127,127,127]
]

LEGACY_RULES = [
    (3,0,0,1),(12,1,0,1),(13,2,0,3),(15,1,0,1),(16,2,0,3),(18,2,0,3),(21,3,0,3),(25,1,0,1),(26,2,0,3),(27,4,0,1),
    (28,2,0,3),(29,4,0,1),(30,5,0,1),(37,6,0,3),(43,7,0,1),(48,7,0,1),(52,8,0,3),(54,9,0,3),(55,10,0,3),(67,-1,0,1),
    (68,-1,0,1),(69,-1,0,1),(70,-1,0,1),(71,-1,0,1),(72,-1,64,1),(76,-1,0,3),(77,-1,0,3),(78,-1,0,3),(79,-1,64,3),
    (80,-1,64,3),(81,-1,64,3),(82,-1,0,3),(83,-1,66,3),(84,-1,64,3),(85,-1,24,3),(86,-1,45057,7),(87,-1,44,7),
    (88,-1,45057,7),(89,-1,43,7),(90,-1,64,3),(91,-1,0,7),(92,-1,0,7),(94,-1,16,7),(95,-1,0,7),(96,-1,1,7),
    (97,-1,1,7),(98,-1,64,7)
]

NPARAMS = 99
PAYLOAD = 226
P_PLAY_MODE, P_LFO1_SPEED, P_LFO1_DEPTH, P_SENS1, P_SENS2, P_UNISON_DETUNE, P_UNISON_VOICES = 38, 43, 44, 50, 51, 75, 93
P_ARP_ON = 59

# Règles heuristiques de détection par mots-clés (ordre de priorité)
CATEGORY_PATTERNS = [
    ("Arp",                r"\b(ARP|ARPEGGIO|ARPS|SEQ|SEQUENCE|SEQUENCER)\b"),
    ("Drums & Percussion", r"\b(DRUM|DRUMS|KICK|SNARE|HAT|HIHAT|HI HAT|CLAP|PERC|PERCUSSION|TOM|CYMBAL|RIM|COWBELL|SHAKER|CONGA|BONGO)\b"),
    ("Bass",               r"\b(BASS|SUB|ACID|REESE|WOBBLE|DONK|303|808|909)\b"),
    ("Pad",                r"\b(PAD|PADS|ATMOS|ATMOSPHERE|AMBIENT|DRONE|SWEEP|CLOUD|WASH|SPACE)\b"),
    ("Strings",            r"\b(STRING|STRINGS|VIOLIN|CELLO|VIOLA|ENSEMBLE|ORCHESTRA|BOWED|PIZZ)\b"),
    ("Brass & Woodwinds",  r"\b(BRASS|HORN|HORNS|TRUMPET|TROMBONE|SAX|FLUTE|OBOE|CLARINET|BASSOON|WIND|WINDS|WOODWIND)\b"),
    ("Organ",              r"\b(ORGAN|HAMMOND|B3|LESLIE|FARFISA|VOX)\b"),
    ("Vocal & Choir",      r"\b(VOCAL|VOCALS|CHOIR|VOICE|VOICES|AHH|OOH|CHORUS|FORMANT)\b"),
    ("Plucks",             r"\b(PLUCK|PLUCKS|PLUCKED|HARP|GUITAR|BANJO|SITAR|KOTO|KALIMBA|MARIMBA|VIBRAPHONE|XYLOPHONE)\b"),
    ("Keys",               r"\b(KEY|KEYS|PIANO|E PIANO|EPIANO|ELECTRIC PIANO|RHODES|WURLI|WURLITZER|CLAV|CLAVINET|HARPSICHORD|CHORD|CHORDS)\b"),
    ("FX",                 r"\b(FX|SFX|EFFECT|EFFECTS|RISER|DOWNLIFTER|LASER|ZAP|NOISE|WHOOSH|GLITCH|ALARM|SIREN)\b"),
    ("Lead",               r"\b(LEAD|LEADS|SOLO|MONO LEAD|SYNC LEAD|PORTAMENTO|GLIDE)\b"),
]

def detect_category_id(name_bytes: bytes, values: list[int]) -> int:
    if values[P_ARP_ON] == 1:
        return CATEGORY_TO_ID["Arp"]

    raw_text = name_bytes.decode("latin-1", errors="ignore")
    normalized = re.sub(r"([a-z])([A-Z])", r"\1 \2", raw_text).upper()
    cleaned = re.sub(r"[^A-Z0-9]+", " ", normalized).strip()

    if not cleaned:
        return DEFAULT_CATEGORY_ID

    for cat_name, pattern in CATEGORY_PATTERNS:
        if re.search(pattern, cleaned):
            return CATEGORY_TO_ID[cat_name]

    return DEFAULT_CATEGORY_ID

def clamp(v, lo, hi):
    return lo if v < lo else (hi if v > hi else v)

def natural_sort_key(s):
    return [int(text) if text.isdigit() else text.lower() for text in re.split(r"(\d+)", s)]

def convert_legacy(v, version):
    group = 1 if version in (0, 100) else (2 if version in (105, 106) else (4 if version in (107, 108) else 0))
    if not group:
        return
    old = list(v)
    for param, table, value, groups in LEGACY_RULES:
        if groups & group:
            v[param] = value if table < 0 else LEGACY_TAB[table][clamp(old[param], 0, 127)]
    v[P_SENS1] = 64 + int(old[P_SENS1] * (127 - old[P_LFO1_DEPTH]) * 63 / (127 * 127))
    v[P_SENS2] = 64 + int(old[P_SENS2] * (127 - old[P_LFO1_SPEED]) * 63 / (127 * 127))
    mono = old[P_PLAY_MODE] != 0
    v[P_UNISON_VOICES] = 4 if mono else 2
    if group == 4:
        v[P_UNISON_DETUNE] = LEGACY_TAB[12 if mono else 11][clamp(old[P_UNISON_DETUNE], 0, 127)]
    else:
        v[P_UNISON_DETUNE] = 70 if mono else 48

def parse_sy1(data: bytes):
    values = list(T_DEF)
    raw_lines = data.splitlines()
    if not raw_lines:
        return None
    name = raw_lines[0][:31]
    version = 0
    lines_count = 0

    for line in raw_lines[1:]:
        line_str = line.decode("latin-1", errors="ignore").strip()
        if not line_str:
            continue
        if "=" in line_str:
            k, _, val_s = line_str.partition("=")
            if k.strip() == "ver":
                try:
                    version = int(val_s.strip())
                except ValueError:
                    pass
        elif "," in line_str:
            id_s, _, val_s = line_str.partition(",")
            try:
                pid = int(id_s.strip())
                val = int(val_s.strip())
                if 0 <= pid < NPARAMS:
                    values[pid] = clamp(val, T_MIN[pid], T_MAX[pid])
                    lines_count += 1
            except ValueError:
                pass

    if lines_count == 0:
        return None

    convert_legacy(values, version)
    for i in range(NPARAMS):
        values[i] = clamp(values[i], T_MIN[i], T_MAX[i])

    return name, values

def pack_record(name: bytes, values: list[int], cat_id: int) -> bytes:
    rec = bytearray(PAYLOAD)
    rec[0] = 0xA5
    rec[1] = 1
    rec[2] = cat_id & 0xFF
    rec[3] = 0xC1
    for i in range(min(23, len(name))):
        if name[i] == 0:
            break
        rec[4 + i] = name[i] if 32 <= name[i] < 127 else 63
    for i in range(NPARAMS):
        rec[28 + 2 * i] = values[i] & 0xFF
        rec[29 + 2 * i] = (values[i] >> 8) & 0xFF
    return bytes(rec)

def c_escape(s: str) -> str:
    return '"' + s.replace("\\", "\\\\").replace('"', '\\"') + '"'

def main():
    if not PRESETS_DIR.is_dir():
        raise FileNotFoundError(f"Répertoire introuvable : {PRESETS_DIR.resolve()}")

    zip_files = sorted(
        [p for p in PRESETS_DIR.iterdir() if p.is_file() and p.suffix.lower() == ".zip"],
        key=lambda p: p.name.lower()
    )

    if not zip_files:
        raise RuntimeError(f"Aucun fichier .zip trouvé dans {PRESETS_DIR}")

    records = []
    bank_indices = []
    sources = []
    cat_counts = {name: 0 for name in CATEGORIES}

    for zip_path in zip_files:
        bank_patches = []
        with zipfile.ZipFile(zip_path, "r") as zf:
            sy1_entries = sorted(
                [
                    info.filename for info in zf.infolist()
                    if not info.is_dir()
                    and info.filename.lower().endswith(".sy1")
                    and not os.path.basename(info.filename).startswith("._")
                    and "__MACOSX/" not in info.filename
                ],
                key=natural_sort_key
            )
            for entry in sy1_entries:
                parsed = parse_sy1(zf.read(entry))
                if parsed:
                    name, values = parsed
                    cat_id = detect_category_id(name, values)
                    cat_counts[CATEGORIES[cat_id - 1]] += 1
                    bank_patches.append(pack_record(name, values, cat_id))

        if bank_patches:
            bank_idx = len(sources)
            sources.append(zip_path.stem)
            for rec in bank_patches:
                records.append(rec)
                bank_indices.append(bank_idx)

    total = len(records)
    if total == 0:
        raise RuntimeError("Aucun patch .sy1 valide n'a été extrait.")
    if total >= MAX_PATCHES:
        raise ValueError(f"Limite dépassée : {total} patches trouvés (doit être strictement inférieur à {MAX_PATCHES}).")

    credits_bytes = f"SY1 custom presets ({total} patches)\n".encode("utf-8")

    out = [
        "/* GENERATED by custom Python script */",
        "#pragma once",
        f"#define FACTORY500_COUNT {total}u",
        "static const uint8_t FACTORY500[FACTORY500_COUNT][BANK_PAYLOAD] = {"
    ]
    for r in records:
        out.append("    {" + ",".join(str(b) for b in r) + "},")
    out.append("};")

    out.append(f"static const uint8_t FACTORY500_BANK[FACTORY500_COUNT] = {{{','.join(str(i) for i in bank_indices)}}};")

    out.append("static const struct { const char *name, *author; } FACTORY500_SOURCE[] = {")
    for src in sources:
        esc = c_escape(src)
        out.append(f"    {{{esc},{esc}}},")
    out.append("};")

    out.append("static const uint8_t FACTORY500_CREDITS[] = {")
    for i in range(0, len(credits_bytes), 100):
        chunk = credits_bytes[i:i+100]
        out.append("    " + ",".join(str(b) for b in chunk) + ",")
    out.append("};")

    OUTPUT_FILE.write_text("\n".join(out) + "\n", encoding="utf-8")
    print(f"Succès : {OUTPUT_FILE} généré avec {total} patches depuis {len(sources)} archive(s) ZIP.")
    print("Répartition détectée :", {k: v for k, v in cat_counts.items() if v > 0})

if __name__ == "__main__":
    main()