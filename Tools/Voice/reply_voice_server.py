"""동료 음성 대답 서버(M3.14). 이 PC에서 온 글을 Supertonic 3(sherpa-onnx, CPU)로 읽어 WAV로 돌려준다.

start_reply_voice_server.ps1이 켠다. 127.0.0.1에서만 받고, 글과 소리를 디스크에 쓰지 않는다.
  POST /v1/audio/speech  {"input": "읽을 글", "lang": "ko"}  ->  16비트 모노 WAV
  GET  /health
앞뒤 무음 자르기와 크기 맞추기는 게임이 한다. 새 요청이 오면 아직 시작하지 않은 앞 요청은 버린다. 이미 만들고 있는 소리는 중간에 멈출 수 없어 끝까지 만든다.
"""
import argparse
import collections
import io
import json
import sys
import threading
import time
import wave
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

import numpy as np
import sherpa_onnx

MAX_TEXT = 300
MAX_BODY = 8192
CACHE_SIZE = 64


def load(model_dir, threads):
    d = Path(model_dir)
    model = sherpa_onnx.OfflineTtsSupertonicModelConfig(
        duration_predictor=str(d / "duration_predictor.int8.onnx"),
        text_encoder=str(d / "text_encoder.int8.onnx"),
        vector_estimator=str(d / "vector_estimator.int8.onnx"),
        vocoder=str(d / "vocoder.int8.onnx"),
        tts_json=str(d / "tts.json"),
        unicode_indexer=str(d / "unicode_indexer.bin"),
        voice_style=str(d / "voice.bin"),
    )
    config = sherpa_onnx.OfflineTtsConfig(
        model=sherpa_onnx.OfflineTtsModelConfig(supertonic=model, num_threads=threads, provider="cpu"))
    if not config.validate():
        raise SystemExit("model files are not valid")
    return sherpa_onnx.OfflineTts(config)


def robot(audio, rate, pitch):
    """높낮이를 없앤다. 일정한 높이의 발진음(자음은 잡음)에 말의 주파수별 크기만 입힌다(채널 보코더)."""
    size = int(rate * 0.032) // 2 * 2
    hop = size // 4
    window = np.hanning(size + 1)[:size].astype(np.float32)
    padded = np.concatenate([np.zeros(size, np.float32), audio, np.zeros(size, np.float32)])
    phase = np.arange(len(padded)) * pitch / rate
    carrier = ((phase % 1 * 2 - 1) + 0.5 * (phase * 1.006 % 1 * 2 - 1)).astype(np.float32)
    noise = np.random.default_rng(1).standard_normal(len(padded)).astype(np.float32)
    edges = np.concatenate([np.arange(80, 1200, 130), np.geomspace(1200, min(9000, rate * 0.48), 17)])
    # 띠마다 주파수 칸이 이어져 있어 시작 칸만 알면 된다.
    _, starts, band, count = np.unique(
        np.digitize(np.fft.rfftfreq(size, 1 / rate), edges), return_index=True, return_inverse=True, return_counts=True)

    def frames(signal):
        return np.lib.stride_tricks.sliding_window_view(signal, size)[:len(padded) - size:hop]

    def levels(spectrum):
        return np.sqrt(np.add.reduceat(spectrum.real ** 2 + spectrum.imag ** 2, starts, axis=1) / count)

    voice = levels(np.fft.rfft(frames(padded) * window))
    hiss = voice[:, -9:].sum(axis=1, keepdims=True) / (voice.sum(axis=1, keepdims=True) + 1e-9)
    source = frames(carrier) * (1 - np.minimum(1, hiss * 2.2)) + frames(noise) * np.minimum(1, 0.04 + hiss * 1.6) * 0.8
    spectrum = np.fft.rfft((source * window).astype(np.float32))
    parts = np.fft.irfft(spectrum * (voice / (levels(spectrum) + 1e-6))[:, band], size) * window
    out = np.zeros(len(padded), np.float32)
    for index, part in enumerate(parts):
        out[index * hop:index * hop + size] += part
    return out[size:size + len(audio)]


class Speaker:
    def __init__(self, args):
        self.args = args
        self.tts = load(args.model, args.threads)
        self.lock = threading.Lock()
        self.number_lock = threading.Lock()
        self.newest = 0
        self.cache = collections.OrderedDict()

    def take_number(self):
        with self.number_lock:
            self.newest += 1
            return self.newest

    def speak(self, text, lang, number):
        """WAV를 돌려준다. 기다리는 동안 더 새로운 요청이 왔으면 None."""
        with self.lock:
            key = (text, lang)
            if key in self.cache:
                self.cache.move_to_end(key)
                return self.cache[key]
            if number != self.newest:
                return None
            config = sherpa_onnx.GenerationConfig()
            config.sid = self.args.speaker
            config.num_steps = self.args.steps
            config.speed = self.args.speed
            config.extra["lang"] = lang
            made = self.tts.generate(text, config)
            rate = made.sample_rate
            audio = np.asarray(made.samples, dtype=np.float32)
            if audio.size and self.args.robot_pitch > 0:
                audio = robot(audio, rate, self.args.robot_pitch)
            peak = np.abs(audio).max() if audio.size else 0
            if peak == 0:
                raise RuntimeError("no audio")
            data = io.BytesIO()
            with wave.open(data, "wb") as out:
                out.setnchannels(1)
                out.setsampwidth(2)
                out.setframerate(rate)
                out.writeframes((audio / peak * 32000).astype("<i2").tobytes())
            if not self.args.no_cache:
                self.cache[key] = data.getvalue()
                while len(self.cache) > CACHE_SIZE:
                    self.cache.popitem(last=False)
            return data.getvalue()


class Handler(BaseHTTPRequestHandler):
    speaker = None

    def reply(self, status, body=b"", kind="text/plain"):
        try:
            self.send_response(status)
            self.send_header("Content-Type", kind)
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)
        except OSError:
            pass  # 게임이 대답을 끊고 연결을 닫았다.

    def do_GET(self):
        self.reply(200 if self.path == "/health" else 404)

    def do_POST(self):
        # JSON만 받는다. 웹 페이지가 이 주소로 몰래 보내는 요청은 브라우저가 먼저 묻는 단계(OPTIONS)에서 막힌다.
        length = self.headers.get("Content-Length") or ""
        length = int(length) if length.isascii() and length.isdigit() else 0
        if self.path != "/v1/audio/speech" or not 0 < length <= MAX_BODY \
                or not (self.headers.get("Content-Type") or "").startswith("application/json"):
            self.close_connection = True
            return self.reply(400)
        try:
            body = json.loads(self.rfile.read(length))
            text, lang = body["input"].strip(), body.get("lang", "ko")
        except (ValueError, KeyError, TypeError, AttributeError):
            return self.reply(400)
        if not text or len(text) > MAX_TEXT or lang not in ("ko", "en"):
            return self.reply(400)
        start = time.perf_counter()
        try:
            data = self.speaker.speak(text, lang, self.speaker.take_number())
        except Exception as error:
            print(f"failed: {error}", flush=True)
            return self.reply(500)
        if data is None:
            return self.reply(409)
        print(f"{(time.perf_counter() - start) * 1000:.0f} ms  {text}", flush=True)
        self.reply(200, data, "audio/wav")

    def log_message(self, *args):
        pass


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--model", required=True)
    parser.add_argument("--port", type=int, default=8179)
    parser.add_argument("--threads", type=int, default=3)
    parser.add_argument("--speaker", type=int, default=2)
    parser.add_argument("--steps", type=int, default=4)
    parser.add_argument("--speed", type=float, default=1.0)
    parser.add_argument("--robot-pitch", type=float, default=140)
    parser.add_argument("--no-cache", action="store_true")
    args = parser.parse_args()
    for stream in (sys.stdout, sys.stderr):
        stream.reconfigure(encoding="utf-8", errors="replace")

    server = ThreadingHTTPServer(("127.0.0.1", args.port), Handler)
    Handler.speaker = Speaker(args)
    # 첫 합성은 느리므로 한 번 만들어 둔다.
    Handler.speaker.speak("준비됐어.", "ko", Handler.speaker.take_number())
    print(f"Reply voice server is ready: http://127.0.0.1:{args.port} (Ctrl+C to stop)", flush=True)
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
