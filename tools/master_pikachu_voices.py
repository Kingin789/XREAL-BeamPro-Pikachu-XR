import os
import wave
import shutil
import subprocess
import numpy as np

PROJ_ROOT = r"h:\ai游戏制作\pikaqiu"
SCRATCH_VOICES = r"C:\Users\Kingin\.gemini\antigravity\brain\0c4abc50-1a17-4db5-9726-8c0c70675837\scratch\pika_voices"
RAW_BACKUP_DIR = os.path.join(PROJ_ROOT, "raw_pikachu", "voices_src")
OUT_VOICE_DIR  = os.path.join(PROJ_ROOT, "android", "app", "src", "main", "assets", "voices")
FFMPEG = shutil.which("ffmpeg") or r"C:\Users\Kingin\AppData\Local\Microsoft\WinGet\Links\ffmpeg.EXE"

SAMPLE_RATE = 24000

# (output_stem, source_file_in_scratch, ss_offset, max_dur, target_rms_db, description)
VOICE_SPECS = [
    ("v00_pikapika_bright",   "showdown_pikachu_starter.mp3", 0.00, 2.50, -14.5, "欢快元气 Pika-Pika! (待机/四足小跑)"),
    ("v01_pikachu_hello",     "gh_ready1.mp3",                0.00, 2.50, -14.5, "热情打招呼 Pi-ka-chu~! (挥手/登场)"),
    ("v02_pika_jump",         "gh_ready2.mp3",                0.00, 2.00, -14.5, "清脆起跳 Pika! (欢呼连跳/后空翻/跨台跳)"),
    ("v03_pikapi_sweet",      "mi_happy.mp3",                 0.00, 2.20, -15.0, "温柔撒娇 Pika-pi~ (摸头享受/跳上掌心)"),
    ("v04_pikachu_affection", "gh_session_end1.mp3",          0.00, 2.60, -15.0, "软糯依恋 Pika-chuuu~ (摇尾讨好/摸头)"),
    ("v05_belly_laugh",       "mi_laughing.mp3",              0.00, 3.20, -14.5, "咯咯大笑 Pika-hehe-hahaha! (戳肚皮大笑)"),
    ("v06_thunder_roar",      "gh_error1.mp3",                0.00, 2.60, -13.5, "高亢放电咆哮 Piii-kaaa!! (十万伏特/伏特冲锋)"),
    ("v07_fierce_mad",        "mi_mad.mp3",                   0.00, 2.00, -13.8, "奶凶发力怒喝 Piii-ka!! (铁尾/电球/生气跺脚)"),
    ("v08_quick_dash",        "gh_yes1.mp3",                  0.00, 1.80, -14.5, "敏捷短促冲刺 Pi-ka! (电光一闪)"),
    ("v09_happy_sing",        "mi_pikapika_chuu.mp3",         0.00, 2.80, -14.5, "开心欢唱 Pika-pika~ Pikachu~! (吃树果/热舞)"),
    ("v10_sleepy_nap",        "gh_precompact1.mp3",           0.00, 2.80, -16.5, "困倦轻柔呢喃 Pika... Pika... (瞌睡蜷眠/散步)"),
    ("v11_startled_zap",      "gh_yes2.mp3",                  0.00, 2.40, -14.5, "激灵惊呼 Pika?! Pika! (惊醒抖毛/戳红脸颊)"),
    ("v12_curious_tilt",      "gh_what1.mp3",                 0.00, 2.20, -15.0, "歪头疑惑 Pi... ka? (歪头好奇1)"),
    ("v13_curious_ask",       "gh_what2.mp3",                 0.00, 2.20, -14.8, "上扬追问 Pi-ka-chu? (歪头好奇2/识别新台面)"),
    ("v14_cute_vpose",        "gh_complete1.mp3",             0.00, 2.50, -14.2, "甜萌得意亮相 Piii-ka-chu~! (卖萌比耶/精灵球秀)"),
    ("v15_sad_whimper",       "mi_sad_cry.mp3",               0.98, 3.55, -15.5, "委屈抽泣 Pika... Pikachu... (委屈垂耳低头)"),
    ("v16_dizzy_spin",        "mi_smash_ko.mp3",              0.00, 2.80, -14.5, "晕眩转圈 Piii-ka-piii-kaaa~! (受击晕眩转星)"),
    ("v17_ear_soft",          "mi_cute3.mp3",                 0.00, 1.80, -15.2, "软萌轻呼 Pika~ (拨弄长耳朵)"),
    ("v18_tail_cheer",        "cand_pika0.mp3",               0.00, 2.20, -14.5, "元气应答 Pika-pi! Pika~! (摸尾巴/召唤上手)"),
]

def decode_mono_f32(src_path, ss_offset, max_dur):
    cmd = [FFMPEG, "-v", "error"]
    if ss_offset > 0:
        cmd += ["-ss", f"{ss_offset:.3f}"]
    cmd += [
        "-i", src_path,
        "-t", f"{max_dur:.3f}",
        "-af", "highpass=f=165",
        "-ac", "1",
        "-ar", str(SAMPLE_RATE),
        "-f", "f32le",
        "pipe:1"
    ]
    raw = subprocess.check_output(cmd)
    return np.frombuffer(raw, dtype=np.float32).copy()

def master_clip(samples, target_rms_db):
    if len(samples) < 400:
        return samples
    # 1. Trim leading & trailing silence relative to peak
    peak = float(np.max(np.abs(samples)))
    if peak < 1e-4:
        return samples
    thresh = max(0.012 * peak, 0.0035)
    env = np.convolve(np.abs(samples), np.ones(120) / 120.0, mode="same")
    idx = np.where(env > thresh)[0]
    if len(idx) > 10:
        i0 = max(0, int(idx[0]) - int(0.008 * SAMPLE_RATE))
        i1 = min(len(samples), int(idx[-1]) + int(0.045 * SAMPLE_RATE))
        samples = samples[i0:i1]

    # 2. Active-frame RMS normalization + soft tanh ceiling limiter (-1.0 dBFS)
    active = samples[np.abs(samples) > 0.08 * np.max(np.abs(samples))]
    rms = float(np.sqrt(np.mean(active ** 2))) if len(active) > 50 else float(np.sqrt(np.mean(samples ** 2)))
    target_rms = 10.0 ** (target_rms_db / 20.0)
    gain = min(4.5, target_rms / max(rms, 1e-4))
    y = samples * gain

    # Soft knee limiter above 0.72 up to 0.90 ceiling
    abs_y = np.abs(y)
    over = abs_y > 0.72
    if np.any(over):
        sign = np.sign(y[over])
        y[over] = sign * (0.72 + 0.18 * np.tanh((abs_y[over] - 0.72) / 0.18))

    # 3. Micro fade-in (6ms) & smooth fade-out (32ms) so zero clicks/pops on XREAL speakers!
    fi = min(int(0.006 * SAMPLE_RATE), len(y) // 4)
    fo = min(int(0.032 * SAMPLE_RATE), len(y) // 3)
    if fi > 1:
        y[:fi] *= np.linspace(0.0, 1.0, fi, dtype=np.float32)
    if fo > 1:
        y[-fo:] *= np.linspace(1.0, 0.0, fo, dtype=np.float32)

    return np.clip(y, -0.95, 0.95)

def main():
    os.makedirs(RAW_BACKUP_DIR, exist_ok=True)
    os.makedirs(OUT_VOICE_DIR, exist_ok=True)

    total_bytes = 0
    for stem, src_name, ss, dur, rms_db, desc in VOICE_SPECS:
        backup_src = os.path.join(RAW_BACKUP_DIR, src_name)
        scratch_src = os.path.join(SCRATCH_VOICES, src_name)
        if os.path.exists(scratch_src) and not os.path.exists(backup_src):
            shutil.copy2(scratch_src, backup_src)
        src_path = backup_src if os.path.exists(backup_src) else scratch_src
        if not os.path.exists(src_path):
            raise FileNotFoundError(f"Missing voice source: {src_path}")

        pcm_f32 = decode_mono_f32(src_path, ss, dur)
        mastered = master_clip(pcm_f32, rms_db)
        pcm_i16 = (mastered * 32767.0).astype(np.int16)

        out_wav = os.path.join(OUT_VOICE_DIR, f"{stem}.wav")
        with wave.open(out_wav, "wb") as wf:
            wf.setnchannels(1)
            wf.setsampwidth(2)
            wf.setframerate(SAMPLE_RATE)
            wf.writeframes(pcm_i16.tobytes())

        sz = os.path.getsize(out_wav)
        total_bytes += sz
        sec = len(pcm_i16) / SAMPLE_RATE
        print(f"  [VOICE] {stem}.wav  ({sec:4.2f}s, {sz/1024:5.1f} KB) - {desc}")

    print(f"=== Mastered {len(VOICE_SPECS)} Authentic Pikachu Voice Clips ({total_bytes/1024:.1f} KB total) ===")

if __name__ == "__main__":
    main()
