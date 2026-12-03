#!/usr/bin/env python3
"""Check guest-clock WAV capture with host audio disabled."""

import argparse
import struct
import subprocess
import tempfile
import wave
from pathlib import Path

from _integration import TestFailure, emulator, entrypoint, log_tail, require, run_guest, wait_for

SAMPLE_RATE = 44100
FRAME_BYTES = 4


def make_roms(work):
    def write_rom(name, code):
        rom = bytearray(1 << 20)
        struct.pack_into(f">{len(code)}I", rom, 0x100, *code)
        (work / f"{name}.bin").write_bytes(rom)

    write_rom("silent", [0x48000000])  # b .
    code = [
        0x3c60010c, 0x60631ffc,  # r3 = DMA buffer - 4
        0x3c801234, 0x6084abcd,  # r4 = one signed 16-bit BE stereo frame
        0x38a00400, 0x7ca903a6,  # r5 = 1024, mtctr r5
        0x94830004, 0x4200fffc,  # stwu r4,4(r3), bdnz back
        0x3c608000,              # r3 = ISA port base
    ]
    ports = [
        (0x4d6, 0x32), (0x489, 0x81), (0x89, 0x0c),  # ch6 byte DMA above 16 MiB
        (0xd8, 0), (0xc8, 0), (0xc8, 0x20),          # buffer at 0x010c2000
        (0xca, 0xff), (0xca, 0x0f), (0xd6, 0x1a),    # 4096 bytes, auto-init playback
        (0xd4, 2),                                   # unmask ch6
    ]
    for reg, value in [(6, 0), (7, 0), (8, 0xdb), (9, 1)]:
        ports.extend([(0x830, reg), (0x831, value)])
    for port, value in ports:
        code.extend([0x38800000 | value, 0x98830000 | port])  # li, stb
    write_rom("playback", code + [0x48000000])
    # Increment the right sample by 7 per source frame and switch to 8000 Hz.
    ramp = code[:7] + [0x38840007, 0x4200fff8] + code[8:]
    ramp[ramp.index(0x388000db)] = 0x388000d0
    write_rom("phase", ramp + [0x48000000])


def read_capture(path, *, frames=None, frame_limit=None):
    try:
        with wave.open(str(path), "rb") as wav:
            require((wav.getnchannels(), wav.getsampwidth(), wav.getframerate()) ==
                    (2, 2, SAMPLE_RATE), f"{path.name}: expected 44100 Hz signed 16-bit stereo")
            count = wav.getnframes()
            if frames is not None:
                require(count == frames, f"{path.name}: expected {frames} frames, got {count}")
            if frame_limit is not None:
                require(0 < count < frame_limit, "SIGTERM did not leave a partial recording")
            # Bound memory even for the interrupted run's much longer nominal duration.
            pcm = bytearray() if frames is not None else None
            for start in range(0, count, 8192):
                batch = min(8192, count - start)
                data = wav.readframes(batch)
                require(len(data) == batch * FRAME_BYTES, f"{path.name}: truncated PCM data")
                if pcm is not None:
                    pcm.extend(data)
            return bytes(pcm) if pcm is not None else None
    except (wave.Error, EOFError) as error:
        raise TestFailure(f"{path.name}: invalid WAV header") from error


def check_interrupted(binary, work, base):
    capture = work / "interrupted.wav"
    log = work / "interrupted.log"
    duration = 6000
    with emulator(binary, work, (*base, "-romdump", "playback.bin", "-seconds", str(duration),
                                 "-wav", capture.name), log=log.name) as child:
        def recording():
            return capture.exists() and capture.stat().st_size >= 8192

        if not wait_for(child, recording, timeout=5) or child.poll() is not None:
            raise TestFailure(f"guest did not start recording before signal\n{log_tail(log)}")
        child.terminate()
        try:
            status = child.wait(timeout=5)
        except subprocess.TimeoutExpired:
            raise TestFailure(f"guest did not exit after SIGTERM\n{log_tail(log)}") from None
        if status != 0:
            raise TestFailure(f"guest exited {status} after SIGTERM\n{log_tail(log)}")
    read_capture(capture, frame_limit=duration * SAMPLE_RATE)


def capture_onset(source_rate):
    # Capture drains every 10 ms. Batches below the 1/16-second startup
    # watermark are silent, and both of our source rates are divisible by 100.
    silent_batches = (source_rate // 16 - 1) // (source_rate // 100)
    return silent_batches * (SAMPLE_RATE // 100)


def expected_ramp(frames, source_rate):
    # The DMA buffer loops after 1024 source frames. Interpolate the two
    # neighboring samples at each output frame's 16.16 source position.
    left = 0x1234
    right_start = 0xabcd - 0x10000
    step = (source_rate << 16) // SAMPLE_RATE
    pcm = bytearray(frames * FRAME_BYTES)
    for i in range(frames):
        index, fraction = divmod(i * step, 1 << 16)
        right = right_start + 7 * (index % 1024)
        neighbor = right_start + 7 * ((index + 1) % 1024)
        interpolated = right + (((neighbor - right) * fraction) >> 16)
        struct.pack_into("<hh", pcm, i * FRAME_BYTES, left, interpolated)
    return pcm


def check_wav(binary, work):
    make_roms(work)
    base = ("-noconfig", "-headless", "-nosound")

    failed = subprocess.run([binary, *base, "-romdump", "silent.bin", "-seconds", "0.01",
                             "-wav", "missing/recording.wav"], cwd=work,
                            capture_output=True, text=True, timeout=10)
    require(failed.returncode != 0 and "cannot create missing/recording.wav" in failed.stderr,
            "recording open failure was not reported to the caller")

    def run(name, *args):
        run_guest(binary, work, (*base, *args), log=f"{name}.log")

    for probe, volume in (("silent", "100"), ("playback", "0")):
        run(probe, "-romdump", f"{probe}.bin", "-seconds", "1",
            "-volume", volume, "-wav", f"{probe}.wav")

    def pcm(name, frames=SAMPLE_RATE):
        return read_capture(work / f"{name}.wav", frames=frames)

    require(pcm("silent") == bytes(SAMPLE_RATE * FRAME_BYTES), "inactive codec must produce silence")
    silence = capture_onset(44100)  # Format register 0xdb selects 16934400 / 384 Hz.
    sample = struct.pack("<hh", 0x1234, 0xabcd - 0x10000)
    require(pcm("playback") == bytes(silence * FRAME_BYTES) + sample * (SAMPLE_RATE - silence),
            "DMA playback did not produce the programmed stereo frame after the startup silence")

    run("suspend", "-romdump", "silent.bin", "-seconds", "0.009", "-suspend")
    run("resume", "-resume", "bebox.sav", "-seconds", "0.002", "-wav", "resumed.wav")
    resumed_frames = SAMPLE_RATE * 2 // 1000
    require(pcm("resumed", resumed_frames) == bytes(resumed_frames * FRAME_BYTES),
            "a new timed recording should start at zero elapsed time after resume")

    run("phase-full", "-romdump", "phase.bin", "-seconds", "1", "-wav", "phase-full.wav")
    run("phase-first", "-romdump", "phase.bin", "-seconds", "0.5",
        "-wav", "phase-first.wav", "-suspend")
    run("phase-rest", "-resume", "bebox.sav", "-seconds", "0.5", "-wav", "phase-rest.wav")
    whole = pcm("phase-full")
    silence = capture_onset(8000)
    onset = silence * FRAME_BYTES
    require(whole[:onset] == bytes(onset), "8000 Hz stream did not start with silence")
    require(whole[onset:] == expected_ramp(SAMPLE_RATE - silence, 8000),
            "8000 Hz playback did not interpolate the programmed PCM ramp")

    first = pcm("phase-first", SAMPLE_RATE // 2)
    rest = pcm("phase-rest", SAMPLE_RATE // 2)
    require(len(set(struct.iter_unpack("<hh", whole[len(first):]))) >= 32,
            "resampler continuity probe must contain a varying signal after the checkpoint")
    require(first + rest == whole, "restoring a timed capture changed PCM phase or queued samples")
    check_interrupted(binary, work, base)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("executable", type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="blink-wav-") as temp:
        check_wav(args.executable.resolve(), Path(temp))


if __name__ == "__main__":
    entrypoint(main)
