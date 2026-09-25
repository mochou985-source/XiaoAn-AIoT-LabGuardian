"use client";

import { useCallback, useEffect, useRef, useState } from "react";
import { Activity, ArrowRight, Bell, BookOpen, Camera, Check, Download, LockKeyhole, LogIn, LogOut, Monitor, RefreshCw, Settings2, ShieldCheck, Unplug } from "lucide-react";
import { Button } from "@/components/ui/button";
import { Badge } from "@/components/ui/badge";
import { Alert, AlertDescription, AlertTitle } from "@/components/ui/alert";
import { Card, CardContent, CardDescription, CardFooter, CardHeader, CardTitle } from "@/components/ui/card";
import { Input } from "@/components/ui/input";
import { Field, FieldGroup, FieldLabel } from "@/components/ui/field";
import { Empty, EmptyDescription, EmptyHeader, EmptyTitle } from "@/components/ui/empty";
import { Skeleton } from "@/components/ui/skeleton";
import { pendingEventSummary } from "@/lib/pendingStats";
import MaixLiveVideo from "./MaixLiveVideo";

type SafetyEvent = { id: string; node_id: string; type: string; severity: string; title: string; detail: string; status: string; created_at: number; acknowledged_by?: string; acknowledged_at?: number };
type SafetyNode = { pending_events?: number; active_events_truncated?: boolean; id: string; name: string; online: boolean; last_seen_at?: number; age_ms?: number; status: string; sensor_quality: string; temperature: number | null; humidity: number | null; smoke_raw: number | null; co2_ppm: number | null; tvoc_ppb: number | null; vision?: { ready: boolean; age_ms?: number; status: string } };
type Overview = { pending_events?: number; nodes: SafetyNode[]; events: SafetyEvent[]; server_time?: number; capabilities?: { ack: boolean; remote_actuation: boolean } };
type Account = { name: string; role: string };
const blank: Overview = { nodes: [], events: [] };
const navigation = [{ id: "overview", label: "安全总览", icon: ShieldCheck }, { id: "vision", label: "视觉巡检", icon: Camera }, { id: "records", label: "事件记录", icon: Bell }, { id: "guidance", label: "实验指导", icon: BookOpen }, { id: "settings", label: "连接与账号", icon: Settings2 }];
const quality = (value: string) => ({ valid: "有效", missing: "缺测", stale: "过期", partial: "部分缺测" }[value] || "未知");
const eventState = (value: string) => ({ active: "待确认", acknowledged: "已确认 · 待恢复", recovered: "已恢复" }[value] || "未知");
const time = (seconds?: number) => seconds ? new Date(seconds * 1000).toLocaleString("zh-CN", { hour12: false }) : "尚未上报";
const reading = (value: unknown, digits = 1) => value !== null && value !== undefined && value !== "" && Number.isFinite(Number(value)) ? Number(value).toFixed(digits) : "—";
const nodeReading = (node: SafetyNode, key: "temperature" | "humidity" | "smoke_raw" | "co2_ppm" | "tvoc_ppb", digits = 1) => node.online && !["missing", "stale"].includes(node.sensor_quality) ? reading(node[key], digits) : "—";
function gatewayUrl(value: string) {
  const url = new URL(value.trim().match(/^https?:\/\//) ? value.trim() : `http://${value.trim()}`);
  if (!["http:", "https:"].includes(url.protocol) || url.username || url.password) throw new Error("请输入不含凭据的HTTP或HTTPS网关地址");
  if (window.location.protocol === "https:" && url.protocol !== "https:") throw new Error("云端HTTPS页面需要可访问的HTTPS网关；局域网HTTP请从本地工作台打开");
  return url.origin + url.pathname.replace(/\/+$/, "");
}
async function request<T = Record<string, unknown>>(base: string, path: string, options: RequestInit = {}): Promise<T> {
  const controller = new AbortController(); const timeout = window.setTimeout(() => controller.abort(), 8000);
  try {
    const response = await fetch(`${base}${path}`, { ...options, cache: "no-store", signal: controller.signal });
    const raw: unknown = await response.json().catch(() => ({}));
    const data = raw && typeof raw === "object" ? raw as Record<string, unknown> : {};
    if (!response.ok) throw new Error(typeof data.detail === "string" ? data.detail : `服务返回HTTP ${response.status}`);
    return data as T;
  } catch (error) {
    if (error instanceof Error && error.name === "AbortError") throw new Error("连接超时，请检查网关地址和网络");
    throw error;
  } finally { window.clearTimeout(timeout); }
}

export default function SafetyConsole() {
  const [view, setView] = useState("overview");
  const [base, setBase] = useState(""); const [draftBase, setDraftBase] = useState("");
  const [data, setData] = useState<Overview>(blank); const [state, setState] = useState("disconnected");
  const [error, setError] = useState(""); const [notice, setNotice] = useState("");
  const [token, setToken] = useState(""); const [account, setAccount] = useState<Account | null>(null);
  const [loginName, setLoginName] = useState(""); const [pin, setPin] = useState("");
  const [busy, setBusy] = useState(""); const [filter, setFilter] = useState("open");
  const [nodeDraft, setNodeDraft] = useState({ id: "", name: "", base_url: "" });
  const requestEpoch = useRef(0);
  useEffect(() => { try { const value = localStorage.getItem("labguardian.cloud.gateway") || ""; if (value) { setDraftBase(value); setBase(gatewayUrl(value)); } } catch { /* An invalid saved address remains disconnected. */ } }, []);
  const refresh = useCallback(async () => {
    if (!base) return;
    const epoch = requestEpoch.current;
    try {
      const result = await request<Overview>(base, "/api/v1/safety/overview");
      if (epoch !== requestEpoch.current) return;
      if (!Array.isArray(result.nodes) || !Array.isArray(result.events)) throw new Error("接口数据不兼容，未将其作为现场状态展示");
      setData(result); setState("live"); setError("");
    } catch (issue) { if (epoch === requestEpoch.current) { setState("error"); setError(issue instanceof Error ? issue.message : "安全服务不可用"); } }
  }, [base]);
  useEffect(() => { if (!base) return; setState("loading"); void refresh(); const timer = setInterval(() => void refresh(), 10000); return () => { clearInterval(timer); requestEpoch.current += 1; }; }, [base, refresh]);
  const connect = async (event: React.FormEvent) => {
    event.preventDefault(); setError("");
    try { const next = gatewayUrl(draftBase); requestEpoch.current += 1; setData(blank); setToken(""); setAccount(null); setBase(next); setState("loading"); localStorage.setItem("labguardian.cloud.gateway", next); if (next === base) await refresh(); else setView("overview"); }
    catch (issue) { setError(issue instanceof Error ? issue.message : "地址无效"); }
  };
  const disconnect = () => { requestEpoch.current += 1; setBase(""); setData(blank); setState("disconnected"); setToken(""); setAccount(null); setError(""); setNotice(""); localStorage.removeItem("labguardian.cloud.gateway"); };
  const login = async (event: React.FormEvent) => {
    event.preventDefault(); setBusy("login"); setNotice("");
    try { const result = await request<{ token: string; account: Account }>(base, "/api/v1/accounts/login", { method: "POST", headers: { "Content-Type": "application/json" }, body: JSON.stringify({ account: loginName, pin, node_id: "" }) }); if (!result.token || !result.account) throw new Error("登录回执不完整"); setToken(result.token); setAccount(result.account); setPin(""); setNotice(result.account.role === "teacher" ? "教师登录成功，可确认事件和注册节点。" : "已登录，只读查看现场；事件确认需要教师权限。"); }
    catch (issue) { setNotice(issue instanceof Error ? issue.message : "登录失败"); }
    finally { setBusy(""); }
  };
  const acknowledge = async (event: SafetyEvent) => {
    if (account?.role !== "teacher" || !token || state !== "live") return;
    setBusy(event.id); setNotice("");
    try { const result = await request<{ event: SafetyEvent }>(base, `/api/v1/safety/events/${encodeURIComponent(event.id)}/ack`, { method: "POST", headers: { Authorization: `Bearer ${token}`, "Content-Type": "application/json" }, body: "{}" }); if (!result.event?.id) throw new Error("没有收到确认回执"); setData((current) => ({ ...current, events: current.events.map((item) => item.id === result.event.id ? result.event : item) })); setNotice("已确认收到，告警仍需现场处置并等待恢复证据。"); }
    catch (issue) { setNotice(issue instanceof Error ? issue.message : "事件确认失败"); }
    finally { setBusy(""); }
  };
  const registerNode = async (event: React.FormEvent) => {
    event.preventDefault(); if (account?.role !== "teacher" || !token) return; setBusy("node"); setNotice("");
    try { await request(base, "/api/v1/safety/nodes", { method: "POST", headers: { Authorization: `Bearer ${token}`, "Content-Type": "application/json" }, body: JSON.stringify(nodeDraft) }); setNotice("节点注册已保存，在线及传感状态以网关实际轮询结果为准。"); setNodeDraft({ id: "", name: "", base_url: "" }); await refresh(); }
    catch (issue) { setNotice(issue instanceof Error ? issue.message : "节点注册失败"); }
    finally { setBusy(""); }
  };
  const download = () => { const output = { exported_at: new Date().toISOString(), source: base, live: state === "live", ...data }; const url = URL.createObjectURL(new Blob([JSON.stringify(output, null, 2)], { type: "application/json" })); const anchor = document.createElement("a"); anchor.href = url; anchor.download = `小安安全事件_${new Date().toISOString().slice(0, 10)}.json`; anchor.click(); URL.revokeObjectURL(url); };
  const live = state === "live"; const teacher = account?.role === "teacher" && Boolean(token);
  const pendingSummary = pendingEventSummary(data);
  const openEvents = data.events.filter((event) => event.status !== "recovered");
  const visibleEvents = data.events.filter((event) => filter === "all" || event.status !== "recovered");
  const unknownNodes = data.nodes.filter((node) => !node.online || node.sensor_quality !== "valid" || !["normal", "warning", "danger"].includes(node.status));
  const headline = !live ? "现场状态待确认" : (openEvents.some((event) => event.severity === "danger") || data.nodes.some((node) => node.status === "danger")) ? "有告警等待现场处置" : (pendingSummary.count || data.nodes.some((node) => node.status === "warning")) ? "有事件需要复核" : !data.nodes.length ? "连接成功，尚未注册设备" : unknownNodes.length ? "部分设备监测不完整" : "当前有效通道未上报告警";
  const eventList = <Card><CardHeader><div className="panel-heading-row"><div><CardTitle>安全事件</CardTitle><CardDescription>确认收到仅记录跟进，不清除告警或直接解除风险。</CardDescription></div><label className="event-filter">显示<select value={filter} onChange={(event) => setFilter(event.target.value)}><option value="open">待处置</option><option value="all">全部记录</option></select></label></div></CardHeader><CardContent>{live && pendingSummary.truncated && <Alert><AlertTitle>当前列表仅显示部分记录</AlertTitle><AlertDescription>待处置总数采用{pendingSummary.exact ? "网关完整统计" : "当前可见记录下限"}，不按列表长度推断事件已全部展示。</AlertDescription></Alert>}{visibleEvents.length ? <div className="event-list">{visibleEvents.map((event) => <article className="event-row" key={event.id}><Badge variant={event.status !== "recovered" && event.severity === "danger" ? "destructive" : "secondary"}>{event.status === "recovered" ? "恢复" : event.severity === "danger" ? "告警" : "复核"}</Badge><div><h3>{event.title}</h3><p>{event.detail}</p><small>{event.node_id} · {time(event.created_at)}</small><div className="event-status">{eventState(event.status)}{event.acknowledged_by ? ` · ${event.acknowledged_by}` : ""}</div></div>{event.status === "active" && <Button variant="outline" disabled={!teacher || !live || Boolean(busy)} onClick={() => void acknowledge(event)}><Check data-icon="inline-start" />{busy === event.id ? "保存中" : "确认收到"}</Button>}</article>)}</div> : <Empty><EmptyHeader><EmptyTitle>{live ? "当前列表没有事件" : "尚未获取事件记录"}</EmptyTitle><EmptyDescription>{live ? "没有记录不代表没有风险，请同时检查节点在线及数据质量。" : "连接安全网关后显示真实事件，未连接不会展示演示数值。"}</EmptyDescription></EmptyHeader></Empty>}</CardContent><CardFooter><span className="muted-note">{teacher ? "操作使用网关教师鉴权并记录确认人。" : "访客只读；教师登录后可确认收到事件。"}</span></CardFooter></Card>;
  return <div className="console-shell"><a className="skip-link" href="#main">跳到主要内容</a><aside className="console-sidebar"><a href="/" className="console-brand"><span className="brand-mark"><Activity aria-hidden="true" /></span><span><strong>小安实验智护</strong><small>安全监管工作台</small></span></a><nav aria-label="主导航">{navigation.map(({ id, label, icon: Icon }) => <button key={id} className={view === id ? "active" : ""} onClick={() => { setView(id); setNotice(""); }} aria-current={view === id ? "page" : undefined}><Icon aria-hidden="true" /><span>{label}</span></button>)}</nav><div className="sidebar-note"><Monitor /><strong>现场数据来自网关</strong><p>ESP32-P4 · ESP32-S3<br />MaixCAM Pro 视觉节点</p><Badge variant="outline">{live ? "网关已连接" : "网关未连接"}</Badge></div><Button variant="ghost" onClick={() => setView("settings")}><LockKeyhole data-icon="inline-start" />{account ? `${account.name} · ${teacher ? "教师" : "只读"}` : "账号与访问权限"}</Button></aside>
    <main id="main" tabIndex={-1} className="console-main"><header className="console-topbar"><div><span>实验室监管</span><span className="topbar-divider">/</span><strong>{navigation.find((item) => item.id === view)?.label}</strong></div><div className="topbar-actions"><Badge variant="secondary">{live ? "实时网关数据" : state === "error" ? "连接中断" : "未获取现场数据"}</Badge><Button variant="outline" disabled={!base || state === "loading"} onClick={() => void refresh()}><RefreshCw data-icon="inline-start" />刷新</Button></div></header>
      <div className="console-content"><div className="page-intro"><span className="eyebrow">LABGUARDIAN / SAFETY</span><h1>{view === "overview" ? "先掌握现场，再进行处置" : navigation.find((item) => item.id === view)?.label}</h1><p>安全监测与事件跟进优先，实验指导和过程记录按需进入。</p></div>
      {error && <Alert variant="destructive"><AlertTitle>未能更新现场状态</AlertTitle><AlertDescription>{error}。已有数据为末次记录，不能表示当前现场。</AlertDescription></Alert>}
      {notice && <Alert><AlertTitle>操作反馈</AlertTitle><AlertDescription>{notice}</AlertDescription></Alert>}
      {view === "overview" && <>{live && (data.nodes.some((node) => node.status === "danger") || openEvents.some((event) => event.severity === "danger")) && <Alert variant="destructive"><AlertTitle>现场告警需要跟进</AlertTitle><AlertDescription>查看事件和节点原始证据；确认收到不会解除风险。</AlertDescription></Alert>}<Card data-section="status"><CardHeader><CardDescription>{base ? `数据源：${base}` : "等待连接可信安全网关"}</CardDescription><CardTitle>{headline}</CardTitle></CardHeader><CardContent><p className="muted-note">监测结论仅覆盖有效通道。离线、缺测和过期数据都需要人工检查；本系统不替代独立保护设备。</p></CardContent><CardFooter><Button variant="outline" onClick={() => setView("settings")}>{base ? "管理连接与节点" : "连接安全网关"}<ArrowRight data-icon="inline-end" /></Button></CardFooter></Card><div className="overview-stats"><article><span>待处置事件</span><strong>{live ? pendingSummary.display : "—"}</strong><small>确认收到后仍需核查恢复</small></article><article><span>在线节点</span><strong>{live ? `${data.nodes.filter((node) => node.online).length} / ${data.nodes.length}` : "—"}</strong><small>连接不代表传感器有效</small></article><article><span>监测不完整</span><strong>{live ? unknownNodes.length : "—"}</strong><small>离线、缺测、过期与部分缺测</small></article></div>{state === "loading" && <div className="loading-grid" aria-label="正在获取监测数据"><Skeleton className="h-28" /><Skeleton className="h-28" /></div>}<div className="dashboard-columns">{eventList}<Card data-section="sensors"><CardHeader><CardTitle>现场节点</CardTitle><CardDescription>每个节点单独展示在线状态与数据质量。</CardDescription></CardHeader><CardContent>{data.nodes.length ? data.nodes.map((node) => <article className="node-card" key={node.id}><div><strong>{node.name || node.id}</strong><Badge variant="outline">{live && node.online ? "在线" : "状态未确认"}</Badge></div><small>{node.id} · 传感{quality(node.sensor_quality)}</small><dl><div><dt>温度</dt><dd>{nodeReading(node, "temperature")} °C</dd></div><div><dt>湿度</dt><dd>{nodeReading(node, "humidity")} %</dd></div><div><dt>烟雾原始值</dt><dd>{nodeReading(node, "smoke_raw", 0)}</dd></div></dl><p>采样距今 {node.age_ms != null && node.age_ms >= 0 ? `${Math.round(node.age_ms / 1000)} 秒` : "未知"}</p></article>) : <Empty><EmptyHeader><EmptyTitle>还没有已注册节点</EmptyTitle><EmptyDescription>连接网关并由教师注册P4地址，随后等待真实轮询结果。</EmptyDescription></EmptyHeader></Empty>}</CardContent></Card></div></>}
      {view === "records" && <><div className="section-actions"><p>事件恢复状态由网关监测更新。这里不提供“手动设为安全”。</p><Button variant="outline" disabled={!data.events.length} onClick={download}><Download data-icon="inline-start" />导出真实事件</Button></div>{eventList}</>}
      {view === "vision" && <><MaixLiveVideo /><Card data-section="vision"><CardHeader><CardTitle>MaixCAM Pro 巡检状态</CardTitle><CardDescription>MaixCAM Pro 负责现场与风险检测，P4 本机摄像头仅用于人脸识别。WiFi 实时视频由上方独立入口手动连接；网关证据抓拍能力单独核实。</CardDescription></CardHeader><CardContent>{data.nodes.length ? <div className="vision-list">{data.nodes.map((node) => <article key={node.id}><Camera /><div><h3>{node.name || node.id}</h3><p>{node.vision?.status || "未收到视觉状态"}</p><small>证据时效：{node.vision?.age_ms != null && node.vision.age_ms >= 0 ? `${Math.round(node.vision.age_ms / 1000)} 秒` : "未知"}</small></div><Badge variant="outline">{live && node.online && node.vision?.ready ? "已上报" : "待接入 / 待验证"}</Badge></article>)}</div> : <Empty><EmptyHeader><EmptyTitle>视觉节点待接入</EmptyTitle><EmptyDescription>先注册工位，检查MaixCAM Pro连接、观察区域和证据时效。</EmptyDescription></EmptyHeader></Empty>}</CardContent><CardFooter><Button variant="outline" disabled>云端抓拍接口未开放</Button></CardFooter></Card></>}
      {view === "guidance" && <Card data-section="guidance"><CardHeader><CardTitle>进入现有实验工作台</CardTitle><CardDescription>保留课程选择、知识问答、实验过程记录和报告。现场安全事件在本控制台继续跟进。</CardDescription></CardHeader><CardContent><p className="muted-note">使用网关原有工作台入口和账号。该链接打开已配置网关，不会把云端页面显示成已连接硬件。</p></CardContent><CardFooter>{base ? <a className="workbench-link" href={base} target="_blank" rel="noreferrer">打开实验工作台 <ArrowRight aria-hidden="true" /></a> : <Button variant="outline" onClick={() => setView("settings")}>先连接网关</Button>}</CardFooter></Card>}
      {view === "settings" && <div className="settings-grid"><Card><CardHeader><CardTitle>网关连接</CardTitle><CardDescription>使用现有网关地址；HTTPS云页面需要HTTPS网关及正确的跨域配置。</CardDescription></CardHeader><CardContent><form id="gateway-form" onSubmit={connect}><FieldGroup><Field><FieldLabel htmlFor="gateway-url">安全网关地址</FieldLabel><Input id="gateway-url" required autoComplete="url" value={draftBase} onChange={(event) => setDraftBase(event.target.value)} placeholder="https://gateway.example.edu" /></Field></FieldGroup></form><p className="muted-note connection-note">仅保存网关地址；账号口令和登录令牌不存入浏览器持久存储。</p></CardContent><CardFooter className="flex gap-2"><Button type="submit" form="gateway-form">连接并读取</Button><Button variant="outline" disabled={!base} onClick={disconnect}><Unplug data-icon="inline-start" />断开</Button></CardFooter></Card><Card><CardHeader><CardTitle>网关账号</CardTitle><CardDescription>沿用现有账号服务，教师权限由后端验证。</CardDescription></CardHeader><CardContent>{account ? <p>当前登录：{account.name}（{teacher ? "教师" : "只读账号"}）</p> : <form id="login-form" onSubmit={login}><FieldGroup><Field><FieldLabel htmlFor="account">账号</FieldLabel><Input id="account" required autoComplete="username" value={loginName} onChange={(event) => setLoginName(event.target.value)} /></Field><Field><FieldLabel htmlFor="pin">口令 / PIN</FieldLabel><Input id="pin" type="password" required autoComplete="current-password" value={pin} onChange={(event) => setPin(event.target.value)} /></Field></FieldGroup></form>}</CardContent><CardFooter>{account ? <Button variant="outline" onClick={() => { setToken(""); setAccount(null); }}><LogOut data-icon="inline-start" />退出登录</Button> : <Button type="submit" form="login-form" disabled={!live || busy === "login"}><LogIn data-icon="inline-start" />{busy === "login" ? "验证中" : "登录网关"}</Button>}</CardFooter></Card><Card><CardHeader><CardTitle>注册现场节点</CardTitle><CardDescription>网关将在自己的局域网内轮询P4；只允许教师注册。</CardDescription></CardHeader><CardContent><form id="node-form" onSubmit={registerNode}><FieldGroup><Field><FieldLabel htmlFor="node-id">节点编号</FieldLabel><Input id="node-id" required disabled={!teacher} value={nodeDraft.id} onChange={(event) => setNodeDraft({ ...nodeDraft, id: event.target.value })} placeholder="填写 /api/status 返回的 node.id" /></Field><Field><FieldLabel htmlFor="node-name">节点名称</FieldLabel><Input id="node-name" required disabled={!teacher} value={nodeDraft.name} onChange={(event) => setNodeDraft({ ...nodeDraft, name: event.target.value })} placeholder="电子实验室 01 号工位" /></Field><Field><FieldLabel htmlFor="node-url">P4局域网地址</FieldLabel><Input id="node-url" required disabled={!teacher} value={nodeDraft.base_url} onChange={(event) => setNodeDraft({ ...nodeDraft, base_url: event.target.value })} placeholder="http://192.168.1.101" /></Field></FieldGroup></form></CardContent><CardFooter><Button type="submit" form="node-form" disabled={!teacher || !live || busy === "node"}>{busy === "node" ? "保存中" : "保存节点"}</Button></CardFooter></Card><Card><CardHeader><CardTitle>现场联动权限</CardTitle><CardDescription>远程动作需要可验证的设备能力、教师权限及物理反馈。</CardDescription></CardHeader><CardContent><p className="muted-note">当前原型仅提供监测、事件确认和记录。风扇、门禁及负载控制不通过云端直接执行；请使用经过验证的现场操作。</p></CardContent><CardFooter><Button variant="outline" disabled><LockKeyhole data-icon="inline-start" />远程联动未开放</Button></CardFooter></Card></div>}
      <footer className="console-footer"><span>小安AIoT实验智护系统 · 产品原型</span><span>{live ? `服务更新时间 ${time(data.server_time)}` : "没有实时数据时不形成正常结论"}</span></footer></div>
    </main></div>;
}
