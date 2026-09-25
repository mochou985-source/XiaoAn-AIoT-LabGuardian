"""LabGuardian LAN gateway — first demonstrable, local-only service.

This service deliberately does not proxy actuator commands.  It provides the
safe, useful part of the private deployment first: knowledge retrieval, a
non-thinking local Qwen call, experiment-context handling, and DOCX reports.
The P4 remains the source of live environment data and the enforcement point
for local safety rules.
"""

from __future__ import annotations

import json
import hashlib
import hmac
import os
import re
import secrets
import socket
import sqlite3
import time
import uuid
from contextlib import closing
from pathlib import Path
from typing import Any
from urllib.error import URLError
from urllib.request import Request, urlopen

from docx import Document
from docx.shared import Pt
from fastapi import FastAPI, Header, HTTPException, Query, Request as HTTPRequest
from fastapi.middleware.cors import CORSMiddleware
from fastapi.responses import FileResponse
from fastapi.staticfiles import StaticFiles
from pydantic import BaseModel, Field
from zeroconf import ServiceInfo
from zeroconf.asyncio import AsyncZeroconf

ROOT = Path(os.environ.get("LABGUARDIAN_DATA_DIR", str(Path(__file__).resolve().parent.parent / ".local/gateway/data")))
KB_ROOT = Path(os.environ.get("LABGUARDIAN_KNOWLEDGE_DIR", str(Path(__file__).resolve().parent.parent / "sdcard_pack/LG/KB")))
REPORT_ROOT = Path(os.environ.get("LABGUARDIAN_REPORT_DIR", str(Path(__file__).resolve().parent.parent / ".local/gateway/reports")))
WEB_ROOT = Path(os.environ.get("LABGUARDIAN_WEB_DIR", str(Path(__file__).resolve().parent.parent / "web_console/dist")))
DB_PATH = ROOT / "labguardian_gateway.sqlite3"
OLLAMA_URL = os.environ.get("OLLAMA_URL", "http://127.0.0.1:11434").rstrip("/")
OLLAMA_MODEL = os.environ.get("OLLAMA_MODEL", "qwen3:4b")
GATEWAY_HOSTNAME = os.environ.get("LABGUARDIAN_GATEWAY_HOSTNAME", "labguardian-gateway.local.")
GATEWAY_PORT = int(os.environ.get("LABGUARDIAN_GATEWAY_PORT", "8000"))
_zeroconf: AsyncZeroconf | None = None
_service_info: ServiceInfo | None = None

for folder in (ROOT, KB_ROOT, REPORT_ROOT, WEB_ROOT):
    folder.mkdir(parents=True, exist_ok=True)

app = FastAPI(title="LabGuardian LAN Gateway", version="0.1.0")
# The current P4 Web page is served from its own LAN address.  This service has
# no credentials or actuator route in this first stage, so cross-origin access
# is restricted to read/agent/report APIs only by route design.  Replace this
# with an explicit origin allow-list and authenticated cookies before deployment
# beyond the competition LAN.
app.add_middleware(
    CORSMiddleware,
    allow_origins=["*"],
    allow_methods=["GET", "POST"],
    allow_headers=["Content-Type", "Authorization"],
)


def db() -> sqlite3.Connection:
    connection = sqlite3.connect(DB_PATH)
    connection.row_factory = sqlite3.Row
    return connection


def init_db() -> None:
    with closing(db()) as connection:
        connection.executescript(
            """
            CREATE TABLE IF NOT EXISTS reports (
                id TEXT PRIMARY KEY,
                session_id TEXT NOT NULL,
                title TEXT NOT NULL,
                file_path TEXT NOT NULL,
                created_at INTEGER NOT NULL
            );
            CREATE TABLE IF NOT EXISTS agent_audit (
                id TEXT PRIMARY KEY,
                session_id TEXT,
                question TEXT NOT NULL,
                card_ids TEXT NOT NULL,
                created_at INTEGER NOT NULL
            );
            CREATE TABLE IF NOT EXISTS accounts (
                id TEXT PRIMARY KEY,
                account TEXT NOT NULL COLLATE NOCASE UNIQUE,
                name TEXT NOT NULL,
                role TEXT NOT NULL CHECK(role IN ('student', 'teacher')),
                group_name TEXT NOT NULL DEFAULT '',
                node_id TEXT NOT NULL DEFAULT '',
                node_label TEXT NOT NULL DEFAULT '',
                face_name TEXT NOT NULL DEFAULT '',
                enabled INTEGER NOT NULL DEFAULT 1,
                pin_salt TEXT NOT NULL,
                pin_hash TEXT NOT NULL,
                created_at INTEGER NOT NULL,
                updated_at INTEGER NOT NULL
            );
            CREATE TABLE IF NOT EXISTS auth_sessions (
                token_hash TEXT PRIMARY KEY,
                account_id TEXT NOT NULL,
                expires_at INTEGER NOT NULL
            );
            """
        )
        connection.commit()


def local_lan_ip() -> str:
    """Find the IPv4 used by this PC's default LAN route without sending traffic."""
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as probe:
        probe.connect(("1.1.1.1", 80))
        return str(probe.getsockname()[0])


@app.on_event("startup")
async def startup() -> None:
    global _zeroconf, _service_info
    init_db()
    await safety_service.start()
    await vision_service.start()
    try:
        lan_ip = local_lan_ip()
        _zeroconf = AsyncZeroconf()
        _service_info = ServiceInfo(
            "_labguardian._tcp.local.",
            "LabGuardian Gateway._labguardian._tcp.local.",
            addresses=[socket.inet_aton(lan_ip)],
            port=GATEWAY_PORT,
            properties={"health": "/health", "api": "/api/v1"},
            server=GATEWAY_HOSTNAME,
        )
        await _zeroconf.async_register_service(_service_info)
    except Exception:
        # Discovery is an enhancement. Some campus/hotspot adapters block
        # multicast; the fixed LAN IPv4 remains usable and must never prevent
        # the local assistant, reports, or browser clients from starting.
        _zeroconf = None
        _service_info = None


@app.on_event("shutdown")
async def shutdown() -> None:
    global _zeroconf, _service_info
    await vision_service.stop()
    await safety_service.stop()
    if _zeroconf and _service_info:
        await _zeroconf.async_unregister_service(_service_info)
    if _zeroconf:
        await _zeroconf.async_close()
    _zeroconf = None
    _service_info = None


def safe_text(value: Any, limit: int = 1200) -> str:
    return str(value or "").strip()[:limit]


def normalize_face_name(value: Any) -> str:
    return safe_text(value, 31).casefold()


def account_public(row: sqlite3.Row) -> dict[str, Any]:
    return {
        "id": row["id"], "name": row["name"], "account": row["account"],
        "role": row["role"], "group": row["group_name"], "nodeId": row["node_id"],
        "nodeLabel": row["node_label"], "faceName": row["face_name"],
        "enabled": bool(row["enabled"]), "createdAt": row["created_at"],
        "updatedAt": row["updated_at"],
    }


def pin_digest(pin: str, salt: str) -> str:
    return hashlib.pbkdf2_hmac("sha256", pin.encode("utf-8"), bytes.fromhex(salt), 180_000).hex()


def validate_pin(pin: str) -> str:
    pin = str(pin or "")
    if not re.fullmatch(r"\d{4,12}", pin):
        raise HTTPException(status_code=422, detail="PIN 必须为 4 至 12 位数字")
    return pin


def issue_session(connection: sqlite3.Connection, account_id: str) -> str:
    token = secrets.token_urlsafe(32)
    token_hash = hashlib.sha256(token.encode("utf-8")).hexdigest()
    now = int(time.time())
    connection.execute("DELETE FROM auth_sessions WHERE expires_at < ?", (now,))
    connection.execute(
        "INSERT INTO auth_sessions(token_hash, account_id, expires_at) VALUES (?, ?, ?)",
        (token_hash, account_id, now + 8 * 3600),
    )
    return token


def require_teacher(authorization: str | None) -> sqlite3.Row:
    token = (authorization or "").removeprefix("Bearer ").strip()
    if not token:
        raise HTTPException(status_code=401, detail="教师会话已失效，请重新使用 PIN 登录")
    token_hash = hashlib.sha256(token.encode("utf-8")).hexdigest()
    with closing(db()) as connection:
        row = connection.execute(
            "SELECT a.* FROM auth_sessions s JOIN accounts a ON a.id=s.account_id "
            "WHERE s.token_hash=? AND s.expires_at>? AND a.enabled=1",
            (token_hash, int(time.time())),
        ).fetchone()
    if not row or row["role"] != "teacher":
        raise HTTPException(status_code=403, detail="需要教师管理员 PIN 会话")
    return row


# Import as a script (uvicorn app:app) or as the gateway package in tests.
try:
    from .safety_api import SafetyService
except ImportError:
    from safety_api import SafetyService
safety_service = SafetyService(db, require_teacher)
app.include_router(safety_service.router)

try:
    from .video_api import create_video_router
    from .vision_api import VisionService
except ImportError:
    from video_api import create_video_router
    from vision_api import VisionService
video_router = create_video_router(require_teacher, DB_PATH)
app.include_router(video_router)
vision_service = VisionService(video_router.video_store)
app.include_router(vision_service.router)

def load_cards() -> list[dict[str, Any]]:
    cards: list[dict[str, Any]] = []
    # Users may copy the P4 SD knowledge pack directly into KB_ROOT.  Each file
    # remains JSONL so one malformed line never breaks the whole knowledge base.
    for path in sorted(KB_ROOT.glob("*.JL")):
        for line_number, line in enumerate(path.read_text(encoding="utf-8", errors="replace").splitlines(), 1):
            line = line.strip()
            if not line:
                continue
            try:
                item = json.loads(line)
            except json.JSONDecodeError:
                continue
            topic = safe_text(item.get("topic"), 120)
            card = safe_text(item.get("card"), 3000)
            if not topic or not card:
                continue
            aliases = item.get("aliases") or ""
            if isinstance(aliases, list):
                aliases = "|".join(map(str, aliases))
            cards.append({
                "id": safe_text(item.get("id") or f"{path.stem.lower()}-{line_number}", 128),
                "domain": safe_text(item.get("domain"), 32),
                "topic": topic,
                "aliases": safe_text(aliases, 500),
                "card": card,
                "source": path.name,
            })
    return cards


def retrieve(query: str, limit: int = 3) -> list[dict[str, Any]]:
    terms = [term for term in re.split(r"[\s，,。；;、/]+", query.lower()) if len(term) >= 2]
    ranked: list[tuple[int, dict[str, Any]]] = []
    for card in load_cards():
        haystack = f"{card['topic']} {card['aliases']} {card['card']}".lower()
        score = sum(3 if term in card["topic"].lower() else 1 for term in terms if term in haystack)
        if score:
            ranked.append((score, card))
    return [card for _, card in sorted(ranked, key=lambda item: item[0], reverse=True)[:limit]]


try:
    from .voice_api import create_voice_router
except ImportError:
    from voice_api import create_voice_router
app.include_router(create_voice_router(retrieve))

class AgentRequest(BaseModel):
    question: str = Field(min_length=1, max_length=1000)
    session_id: str = Field(default="", max_length=100)
    experiment: str = Field(default="", max_length=160)
    current_step: str = Field(default="", max_length=300)
    latest_measurement: str = Field(default="", max_length=600)
    measurements: list[str] = Field(default_factory=list, max_length=30)
    calculation_summary: str = Field(default="", max_length=1600)
    language: str = Field(default="zh-CN", max_length=16)


def call_ollama(prompt: str) -> str:
    payload = json.dumps({
        "model": OLLAMA_MODEL,
        "stream": False,
        "think": False,
        "messages": [
            {
                "role": "system",
                "content": (
                    "你是小安实验助手。只依据给出的知识卡、实验步骤和实测数据回答。"
                    "不虚构读数，不替代教师的危险操作判断。默认简洁：先给可执行的一步，再说明记录什么；"
                    "若关键数据缺失，只问一个最必要的问题。不要输出思考过程、工具描述、Markdown 表格或客套话。"
                ),
            },
            {"role": "user", "content": prompt},
        ],
        "options": {"num_ctx": 4096, "temperature": 0.25},
    }, ensure_ascii=False).encode("utf-8")
    request = Request(f"{OLLAMA_URL}/api/chat", data=payload, headers={"Content-Type": "application/json"}, method="POST")
    try:
        with urlopen(request, timeout=45) as response:
            result = json.loads(response.read().decode("utf-8"))
    except (URLError, TimeoutError, json.JSONDecodeError) as error:
        raise HTTPException(status_code=503, detail=f"本地模型暂不可用：{error}") from error
    answer = safe_text((result.get("message") or {}).get("content"), 4000)
    if not answer:
        raise HTTPException(status_code=503, detail="本地模型没有返回最终回答")
    return answer


@app.get("/health")
def health() -> dict[str, Any]:
    return {
        "ok": True,
        "model": f"{OLLAMA_MODEL} · 非思考模式",
        "services": {"knowledge": True, "agent": True, "reports": True, "auth": True, "node_fleet": True},
        "data_root": str(ROOT),
        "knowledge_cards": len(load_cards()),
        "lan_endpoint": f"http://{GATEWAY_HOSTNAME.rstrip('.')}:{GATEWAY_PORT}",
    }


@app.get("/api/v1/knowledge/search")
def knowledge_search(q: str = Query(min_length=1, max_length=200)) -> dict[str, Any]:
    cards = retrieve(q)
    return {"query": q, "cards": cards, "count": len(cards)}


@app.post("/api/v1/agent/answer")
def agent_answer(request: AgentRequest) -> dict[str, Any]:
    cards = retrieve(request.question)
    references = "\n".join(f"[{card['id']}] {card['topic']}：{card['card']}" for card in cards) or "未命中本地知识卡；不要编造具体实验步骤。"
    recorded_measurements = "\n".join(f"- {safe_text(item, 700)}" for item in request.measurements) or "无正式记录"
    prompt = (
        f"实验：{request.experiment or '未选择'}\n当前步骤：{request.current_step or '未提供'}\n"
        f"最新实测：{request.latest_measurement or '尚无'}\n全部正式记录：\n{recorded_measurements}\n"
        f"确定性计算结果：{request.calculation_summary or '暂无'}\n用户问题：{request.question}\n\n可用知识卡：\n{references}"
    )
    answer = call_ollama(prompt)
    audit_id = uuid.uuid4().hex
    with closing(db()) as connection:
        connection.execute(
            "INSERT INTO agent_audit(id, session_id, question, card_ids, created_at) VALUES (?, ?, ?, ?, ?)",
            (audit_id, request.session_id, request.question, json.dumps([card["id"] for card in cards], ensure_ascii=False), int(time.time())),
        )
        connection.commit()
    return {"answer": answer, "references": [{"id": card["id"], "topic": card["topic"], "source": card["source"]} for card in cards], "audit_id": audit_id}


class AccountCreateRequest(BaseModel):
    name: str = Field(min_length=1, max_length=80)
    account: str = Field(min_length=1, max_length=48)
    role: str = Field(default="student")
    group: str = Field(default="", max_length=120)
    node_id: str = Field(default="", max_length=96)
    node_label: str = Field(default="", max_length=96)
    pin: str = Field(min_length=4, max_length=12)


class AccountLoginRequest(BaseModel):
    account_id: str = Field(min_length=1, max_length=64)
    pin: str = Field(min_length=4, max_length=12)
    node_id: str = Field(default="", max_length=96)


class AccountFaceBindRequest(BaseModel):
    account_id: str = Field(min_length=1, max_length=64)
    pin: str = Field(min_length=4, max_length=12)
    face_name: str = Field(min_length=1, max_length=31)
    node_id: str = Field(min_length=1, max_length=96)


class AccountEnableRequest(BaseModel):
    enabled: bool


@app.get("/api/v1/accounts")
def list_accounts(node_id: str = Query(default="", max_length=96)) -> dict[str, Any]:
    with closing(db()) as connection:
        if node_id:
            rows = connection.execute(
                "SELECT * FROM accounts WHERE role='teacher' OR node_id=? ORDER BY role DESC, created_at ASC",
                (node_id,),
            ).fetchall()
        else:
            rows = connection.execute("SELECT * FROM accounts ORDER BY role DESC, created_at ASC").fetchall()
    return {"accounts": [account_public(row) for row in rows]}


@app.post("/api/v1/accounts")
def create_account(request: AccountCreateRequest, http_request: HTTPRequest, authorization: str | None = Header(default=None)) -> dict[str, Any]:
    role = "teacher" if request.role == "teacher" else "student"
    if role == "teacher":
        with closing(db()) as connection:
            has_teacher = connection.execute("SELECT 1 FROM accounts WHERE role='teacher' LIMIT 1").fetchone()
        if has_teacher:
            require_teacher(authorization)
        elif not http_request.client or http_request.client.host not in ("127.0.0.1", "::1"):
            raise HTTPException(403, "首次教师账号请在网关本机初始化；不允许远程自授管理员权限")
    name = safe_text(request.name, 80)
    account = safe_text(request.account, 48)
    node_id = "FLEET" if role == "teacher" else safe_text(request.node_id, 96)
    node_label = "教师管理员" if role == "teacher" else safe_text(request.node_label, 96)
    pin = validate_pin(request.pin)
    if not account:
        raise HTTPException(status_code=422, detail="请填写学号或工号")
    if role == "student" and not node_id:
        raise HTTPException(status_code=422, detail="学生账号必须绑定一台已连接 P4")
    now = int(time.time())
    account_id = f"ACC-{uuid.uuid4().hex[:16].upper()}"
    salt = secrets.token_hex(16)
    with closing(db()) as connection:
        try:
            connection.execute(
                "INSERT INTO accounts(id, account, name, role, group_name, node_id, node_label, pin_salt, pin_hash, created_at, updated_at) "
                "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)",
                (account_id, account, name, role, safe_text(request.group, 120), node_id, node_label,
                 salt, pin_digest(pin, salt), now, now),
            )
            row = connection.execute("SELECT * FROM accounts WHERE id=?", (account_id,)).fetchone()
            token = issue_session(connection, account_id)
            connection.commit()
        except sqlite3.IntegrityError as error:
            raise HTTPException(status_code=409, detail="该学号或工号已存在，请直接登录") from error
    return {"account": account_public(row), "token": token}


@app.post("/api/v1/accounts/login")
def login_account(request: AccountLoginRequest) -> dict[str, Any]:
    pin = validate_pin(request.pin)
    with closing(db()) as connection:
        row = connection.execute("SELECT * FROM accounts WHERE id=?", (request.account_id,)).fetchone()
        if not row or not row["enabled"]:
            raise HTTPException(status_code=404, detail="账号不存在或已停用")
        if row["role"] == "student" and row["node_id"] != safe_text(request.node_id, 96):
            raise HTTPException(status_code=403, detail="该学生账号不属于当前 P4 节点")
        if not hmac.compare_digest(row["pin_hash"], pin_digest(pin, row["pin_salt"])):
            raise HTTPException(status_code=401, detail="PIN 不正确")
        token = issue_session(connection, row["id"])
        connection.commit()
    return {"account": account_public(row), "token": token}


@app.post("/api/v1/accounts/bind-face")
def bind_account_face(request: AccountFaceBindRequest) -> dict[str, Any]:
    pin = validate_pin(request.pin)
    face_name = safe_text(request.face_name, 31)
    normalized = normalize_face_name(face_name)
    node_id = safe_text(request.node_id, 96)
    with closing(db()) as connection:
        row = connection.execute("SELECT * FROM accounts WHERE id=?", (request.account_id,)).fetchone()
        if not row or not row["enabled"]:
            raise HTTPException(status_code=404, detail="账号不存在或已停用")
        if row["role"] == "student" and row["node_id"] != node_id:
            raise HTTPException(status_code=403, detail="学生人脸只能绑定所属 P4")
        if not hmac.compare_digest(row["pin_hash"], pin_digest(pin, row["pin_salt"])):
            raise HTTPException(status_code=401, detail="PIN 不正确")
        duplicates = connection.execute(
            "SELECT id, face_name FROM accounts WHERE id<>? AND enabled=1 AND (role='teacher' OR node_id=?)",
            (row["id"], node_id),
        ).fetchall()
        if any(normalize_face_name(item["face_name"]) == normalized for item in duplicates):
            raise HTTPException(status_code=409, detail="该 P4 人脸已绑定其他账号")
        now = int(time.time())
        connection.execute("UPDATE accounts SET face_name=?, updated_at=? WHERE id=?", (face_name, now, row["id"]))
        updated = connection.execute("SELECT * FROM accounts WHERE id=?", (row["id"],)).fetchone()
        connection.commit()
    return {"account": account_public(updated)}


@app.post("/api/v1/accounts/{account_id}/enabled")
def set_account_enabled(account_id: str, request: AccountEnableRequest, authorization: str | None = Header(default=None)) -> dict[str, Any]:
    teacher = require_teacher(authorization)
    if teacher["id"] == account_id and not request.enabled:
        raise HTTPException(status_code=422, detail="不能停用当前教师管理员账号")
    with closing(db()) as connection:
        connection.execute("UPDATE accounts SET enabled=?, updated_at=? WHERE id=?", (int(request.enabled), int(time.time()), account_id))
        row = connection.execute("SELECT * FROM accounts WHERE id=?", (account_id,)).fetchone()
        connection.commit()
    if not row:
        raise HTTPException(status_code=404, detail="账号不存在")
    return {"account": account_public(row)}


class ReportRequest(BaseModel):
    session_id: str = Field(min_length=1, max_length=100)
    title: str = Field(min_length=1, max_length=160)
    student_name: str = Field(default="", max_length=80)
    student_account: str = Field(default="", max_length=80)
    goal: str = Field(default="", max_length=1000)
    instruments: list[str] = Field(default_factory=list)
    steps: list[str] = Field(default_factory=list)
    measurements: list[dict[str, Any]] = Field(default_factory=list)
    calculation_summary: str = Field(default="", max_length=1600)
    analysis: str = Field(default="", max_length=1600)
    conclusion: str = Field(default="", max_length=1600)


def add_heading(document: Document, title: str) -> None:
    document.add_heading(title, level=1)


@app.post("/api/v1/reports")
def create_report(request: ReportRequest) -> dict[str, str]:
    report_id = uuid.uuid4().hex[:16]
    path = REPORT_ROOT / f"{report_id}.docx"
    document = Document()
    style = document.styles["Normal"]
    style.font.name = "Microsoft YaHei"
    style.font.size = Pt(10.5)
    document.add_heading(f"{request.title}实验报告", level=0)
    document.add_paragraph(f"学生：{request.student_name or '未填写'}    学号：{request.student_account or '未填写'}")
    add_heading(document, "一、实验目的")
    document.add_paragraph(request.goal or "未填写")
    add_heading(document, "二、仪器与材料")
    document.add_paragraph("、".join(request.instruments) or "未填写")
    add_heading(document, "三、实验步骤")
    for step in request.steps:
        document.add_paragraph(safe_text(step, 400), style="List Number")
    add_heading(document, "四、测量数据")
    table = document.add_table(rows=1, cols=4)
    for cell, title in zip(table.rows[0].cells, ("时间", "步骤", "记录项目", "结果")):
        cell.text = title
    for measurement in request.measurements:
        cells = table.add_row().cells
        for cell, value in zip(cells, (measurement.get("time"), measurement.get("step"), measurement.get("label"), measurement.get("value"))):
            cell.text = safe_text(value, 600)
    add_heading(document, "五、自动计算")
    document.add_paragraph(request.calculation_summary or "无自动计算结果")
    add_heading(document, "六、分析与结论")
    document.add_paragraph(request.analysis or "待填写")
    document.add_paragraph(request.conclusion or "待填写")
    document.save(path)
    with closing(db()) as connection:
        connection.execute("INSERT INTO reports(id, session_id, title, file_path, created_at) VALUES (?, ?, ?, ?, ?)", (report_id, request.session_id, request.title, str(path), int(time.time())))
        connection.commit()
    return {"id": report_id, "download_url": f"/api/v1/reports/{report_id}.docx"}


@app.get("/api/v1/reports/{report_id}.docx")
def download_report(report_id: str) -> FileResponse:
    with closing(db()) as connection:
        row = connection.execute("SELECT title, file_path FROM reports WHERE id = ?", (report_id,)).fetchone()
    if not row or not Path(row["file_path"]).is_file():
        raise HTTPException(status_code=404, detail="报告不存在")
    filename = f"{safe_text(row['title'], 80)}_实验报告.docx"
    return FileResponse(row["file_path"], filename=filename, media_type="application/vnd.openxmlformats-officedocument.wordprocessingml.document")


# The same Web workbench is available from the LAN gateway.  It lets phones
# and laptops use the experiment session, local Agent and reports without a
# separate development server. P4 still supplies its own live safety API.
app.mount("/", StaticFiles(directory=str(WEB_ROOT), html=True), name="web")
