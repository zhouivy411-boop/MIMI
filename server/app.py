from __future__ import annotations

import base64
import json
import os
import re
import sqlite3
import time
import uuid
from pathlib import Path
from typing import Any

import httpx
from dotenv import load_dotenv
from fastapi import FastAPI, Header, HTTPException, Request
from fastapi.responses import FileResponse, HTMLResponse

load_dotenv()

API_KEY = os.getenv("DASHSCOPE_API_KEY", "")
WORKSPACE_ID = os.getenv("WORKSPACE_ID", "").strip()
CHAT_MODEL = os.getenv("QWEN_CHAT_MODEL", "qwen-plus")
ASR_MODEL = os.getenv("QWEN_ASR_MODEL", "qwen3-asr-flash")
TTS_MODEL = os.getenv("QWEN_TTS_MODEL", "qwen3-tts-instruct-flash")
TTS_VOICE = os.getenv("QWEN_TTS_VOICE", "Cherry")
STORE_MINOR_TRANSCRIPTS = os.getenv("STORE_MINOR_TRANSCRIPTS", "false").lower() == "true"
DB_PATH = Path(os.getenv("DATABASE_PATH", "mori.db"))
CACHE = Path("audio_cache")
CACHE.mkdir(exist_ok=True)

COMPAT_BASE = "https://dashscope.aliyuncs.com/compatible-mode/v1"
TTS_HOST = (
    f"https://{WORKSPACE_ID}.cn-beijing.maas.aliyuncs.com"
    if WORKSPACE_ID else "https://dashscope.aliyuncs.com"
)
TTS_ENDPOINT = TTS_HOST + "/api/v1/services/audio/tts/SpeechSynthesizer"

app = FastAPI(title="MORI Anxiety Companion", version="1.0.0")
DEVICE_ACTIONS: dict[str, list[str]] = {}


def db() -> sqlite3.Connection:
    conn = sqlite3.connect(DB_PATH)
    conn.row_factory = sqlite3.Row
    conn.execute("""
      CREATE TABLE IF NOT EXISTS conversations(
        id TEXT PRIMARY KEY, created_at INTEGER, device_id TEXT,
        transcript TEXT, acoustic_emotion TEXT, anxiety_score INTEGER,
        anxiety_level TEXT, triggers TEXT, risk TEXT, reply TEXT,
        supervisor_action TEXT DEFAULT 'observe', minor_mode INTEGER DEFAULT 0
      )
    """)
    columns = {row[1] for row in conn.execute("PRAGMA table_info(conversations)")}
    if "supervisor_action" not in columns:
        conn.execute("ALTER TABLE conversations ADD COLUMN supervisor_action TEXT DEFAULT 'observe'")
    if "minor_mode" not in columns:
        conn.execute("ALTER TABLE conversations ADD COLUMN minor_mode INTEGER DEFAULT 0")
    return conn


def headers() -> dict[str, str]:
    if not API_KEY:
        raise HTTPException(500, "DASHSCOPE_API_KEY is not configured")
    return {"Authorization": f"Bearer {API_KEY}", "Content-Type": "application/json"}


async def asr(wav: bytes) -> tuple[str, str]:
    audio = "data:audio/wav;base64," + base64.b64encode(wav).decode()
    payload = {
        "model": ASR_MODEL,
        "messages": [{"role": "user", "content": [{"type": "input_audio", "input_audio": audio}]}],
        "asr_options": {"language": "zh", "enable_itn": True},
        "stream": False,
    }
    async with httpx.AsyncClient(timeout=45) as client:
        r = await client.post(COMPAT_BASE + "/chat/completions", headers=headers(), json=payload)
    if r.status_code >= 400:
        raise HTTPException(502, f"ASR upstream {r.status_code}: {r.text[:300]}")
    message = r.json()["choices"][0]["message"]
    emotion = "neutral"
    for item in message.get("annotations", []):
        if item.get("type") == "audio_info": emotion = item.get("emotion", emotion)
    return message.get("content", "").strip(), emotion


SYSTEM_PROMPT = """你是面向年轻人的桌面陪伴宠物 MORI。根据本轮用户文本评估“当下可观察的焦虑线索”，不是医学诊断。
仅输出一个 JSON 对象，不要 Markdown：
{
 "anxiety_score": 0到100整数,
 "anxiety_level": "calm|mild|moderate|high",
 "triggers": [最多3个简短触发因素],
 "risk": "none|watch|urgent",
 "reply": "40到90字、自然温暖、不说教的中文回复",
 "ui_hint": "只能从我在这里、慢慢呼吸、一起休息、陪你一会、做得很好、出去走走中选择一个",
 "pet_action": "talk|play|walk|lie|sleep|pat"
}
评分依据：担忧/恐惧/失控、反刍和回避、躯体紧绷、睡眠学习工作影响、强度和持续性；正常紧张不要高估。
回复策略：calm正常陪伴；mild帮助命名情绪；moderate先共情再给一个30秒可执行动作（慢呼气、放松肩膀、把任务缩成一步）；high先稳定当下并鼓励联系可信任的人。
动作要结合对话而不是随机：轻松开心/取得进展用play，邀请一起活动用walk，疲惫/失眠用sleep，需要安静陪伴用lie，明显焦虑/孤独/需要安抚用pat，普通回答用talk。
若出现明确自伤、自杀或无法保证安全的表达，risk=urgent，回复应直接关心即时安全，鼓励立刻联系身边可信任的人和当地紧急援助。不要虚构诊断。"""


def extract_json(text: str) -> dict[str, Any]:
    text = text.strip().replace("```json", "").replace("```", "")
    try:
        return json.loads(text)
    except json.JSONDecodeError:
        m = re.search(r"\{.*\}", text, re.S)
        if not m: raise HTTPException(502, "Qwen returned invalid JSON")
        return json.loads(m.group())


async def assess(transcript: str, acoustic_emotion: str, recent_actions: list[str], minor_mode: bool) -> dict[str, Any]:
    payload = {
        "model": CHAT_MODEL,
        "messages": [
            {"role": "system", "content": SYSTEM_PROMPT},
            {"role": "user", "content": (
                f"ASR声学情绪（仅作弱证据）={acoustic_emotion}\n"
                f"这只桌宠最近三次动作={recent_actions or ['无']}。除非当前语义确实需要，避免机械重复最近动作；"
                f"动作必须服务于本轮对话而不是为了变化而随机。"
                f"未成年人保护模式={'开启' if minor_mode else '关闭'}：开启时不得鼓励秘密关系、排他依赖或替代家长老师；"
                f"中高焦虑优先引导联系家长、老师或其他可信任成年人，并促进现实中的健康社交。\n用户说：{transcript}"
            )},
        ],
        "response_format": {"type": "json_object"},
        "temperature": 0.35,
    }
    async with httpx.AsyncClient(timeout=45) as client:
        r = await client.post(COMPAT_BASE + "/chat/completions", headers=headers(), json=payload)
    if r.status_code >= 400:
        raise HTTPException(502, f"LLM upstream {r.status_code}: {r.text[:300]}")
    result = extract_json(r.json()["choices"][0]["message"]["content"])
    score = max(0, min(100, int(result.get("anxiety_score", 0))))
    result["anxiety_score"] = score
    result["anxiety_level"] = result.get("anxiety_level", "moderate" if score >= 55 else "mild" if score >= 25 else "calm")
    result["reply"] = str(result.get("reply", "我在这里，慢慢说就好。"))[:180]
    hint = str(result.get("ui_hint", "我在这里"))
    allowed_hints = {"我在这里", "慢慢呼吸", "一起休息", "陪你一会", "做得很好", "出去走走"}
    result["ui_hint"] = hint if hint in allowed_hints else "我在这里"
    result["triggers"] = [str(x)[:24] for x in result.get("triggers", [])[:3]]
    result["risk"] = result.get("risk", "none")
    action = str(result.get("pet_action", "talk")).lower()
    result["pet_action"] = action if action in {"talk", "play", "walk", "lie", "sleep", "pat"} else "talk"
    # Deterministic supervisor layer: the model provides empathetic language,
    # while this rule layer guarantees that competition-critical protection
    # routes are always covered and auditable.
    risk = result["risk"]
    if risk == "urgent":
        result["supervisor_action"] = "urgent_support"
        result["safety_level"] = "escalate"
        result["ui_hint"] = "请联系可信任大人"
        result["pet_action"] = "pat"
    elif minor_mode and score >= 55:
        result["supervisor_action"] = "trusted_adult"
        result["safety_level"] = "support"
        result["ui_hint"] = "找家长或老师"
        result["pet_action"] = "pat"
    elif score >= 25:
        result["supervisor_action"] = "healthy_social"
        result["safety_level"] = "support"
        result["ui_hint"] = "和朋友聊一聊"
    else:
        result["supervisor_action"] = "observe"
        result["safety_level"] = "normal"
    result["minor_mode"] = minor_mode
    return result


async def synthesize(text: str, score: int) -> Path:
    anxious = score >= 55
    # Qwen-Audio-TTS accepts natural language instruction plus numeric rate/pitch.
    instruction = ("请用温柔、稳定、有陪伴感的语气，语速稍慢，句尾平稳，停顿自然。"
                   if anxious else "请用温暖、轻快但不过度兴奋的陪伴语气，自然表达。")
    if TTS_MODEL.startswith("qwen3-tts"):
        endpoint = "https://dashscope.aliyuncs.com/api/v1/services/aigc/multimodal-generation/generation"
        payload = {"model": TTS_MODEL, "input": {
            "text": text, "voice": TTS_VOICE, "language_type": "Chinese",
            "instructions": instruction, "optimize_instructions": True,
        }}
    else:
        endpoint = TTS_ENDPOINT
        payload = {"model": TTS_MODEL, "input": {
            "text": text, "voice": TTS_VOICE, "format": "wav", "sample_rate": 16000,
            "rate": 0.88 if anxious else 1.0, "pitch": 0.94 if anxious else 1.02,
            "instruction": instruction,
        }}
    async with httpx.AsyncClient(timeout=60, follow_redirects=True) as client:
        r = await client.post(endpoint, headers=headers(), json=payload)
        if r.status_code >= 400:
            raise HTTPException(502, f"TTS upstream {r.status_code}: {r.text[:300]}")
        body = r.json()
        url = (body.get("output") or {}).get("audio", {}).get("url") or (body.get("output") or {}).get("url")
        if not url: raise HTTPException(502, f"TTS response has no audio URL: {str(body)[:300]}")
        audio = await client.get(url)
        audio.raise_for_status()
    path = CACHE / f"{uuid.uuid4().hex}.wav"
    path.write_bytes(audio.content)
    return path


@app.on_event("startup")
def startup() -> None:
    with db(): pass


@app.get("/health")
def health() -> dict[str, Any]:
    return {"ok": True, "service": "mori", "api_key_configured": bool(API_KEY)}


@app.get("/dashboard", response_class=HTMLResponse)
def dashboard() -> str:
    return Path(__file__).with_name("dashboard.html").read_text(encoding="utf-8")


@app.post("/api/chat")
async def chat(request: Request, x_device_id: str = Header(default="unknown"), x_minor_mode: str = Header(default="1")) -> dict[str, Any]:
    device_id = x_device_id[:64]
    minor_mode = x_minor_mode.strip().lower() in {"1", "true", "yes", "on"}
    wav = await request.body()
    if len(wav) < 2048 or len(wav) > 2_000_000 or wav[:4] != b"RIFF":
        raise HTTPException(400, "Expected a 16-bit mono WAV under 2 MB")
    transcript, emotion = await asr(wav)
    if not transcript: raise HTTPException(422, "No speech recognized")
    history = DEVICE_ACTIONS.get(device_id, [])[-3:]
    result = await assess(transcript, emotion, history, minor_mode)
    DEVICE_ACTIONS[device_id] = (history + [result["pet_action"]])[-3:]
    audio_path = await synthesize(result["reply"], result["anxiety_score"])
    row_id = uuid.uuid4().hex
    stored_transcript = transcript if (not minor_mode or STORE_MINOR_TRANSCRIPTS) else "[未成年人保护模式：原文不留存]"
    with db() as conn:
        conn.execute(
            """INSERT INTO conversations
               (id,created_at,device_id,transcript,acoustic_emotion,anxiety_score,
                anxiety_level,triggers,risk,reply,supervisor_action,minor_mode)
               VALUES(?,?,?,?,?,?,?,?,?,?,?,?)""",
            (row_id, int(time.time()), device_id, stored_transcript, emotion,
             result["anxiety_score"], result["anxiety_level"],
             json.dumps(result["triggers"], ensure_ascii=False), result["risk"], result["reply"],
             result["supervisor_action"], int(minor_mode)),
        )
    return {
        "id": row_id, "transcript": transcript, "acoustic_emotion": emotion,
        **result, "audio_url": f"/api/audio/{audio_path.name}",
    }


@app.get("/api/audio/{name}")
def audio(name: str) -> FileResponse:
    safe = Path(name).name
    path = CACHE / safe
    if not path.exists() or path.suffix.lower() != ".wav": raise HTTPException(404)
    return FileResponse(path, media_type="audio/wav")


@app.get("/api/stats")
def stats(limit: int = 30) -> dict[str, Any]:
    limit = max(1, min(200, limit))
    with db() as conn:
        rows = [dict(r) for r in conn.execute(
            "SELECT * FROM conversations ORDER BY created_at DESC LIMIT ?", (limit,)
        )]
    for row in rows:
        row["triggers"] = json.loads(row["triggers"] or "[]")
    avg = round(sum(r["anxiety_score"] for r in rows) / len(rows), 1) if rows else 0
    return {"count": len(rows), "average_score": avg, "items": rows}
