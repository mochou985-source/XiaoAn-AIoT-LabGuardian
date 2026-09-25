"use client";
import { useEffect, useState } from "react";
import { Play, Square, Video } from "lucide-react";
import { Button } from "@/components/ui/button";
import { Card, CardContent, CardDescription, CardHeader, CardTitle } from "@/components/ui/card";
import { Field, FieldLabel } from "@/components/ui/field";
import { Input } from "@/components/ui/input";
import { Alert, AlertDescription, AlertTitle } from "@/components/ui/alert";
import { normalizeMaixAddress, maixStreamUrl, validateMaixStreamStatus } from "@/lib/maixStream";

const storageKey = "labguardian.maix.wifi.video";
export default function MaixLiveVideo() {
  const [streamBase, setStreamBase] = useState('');
  const [draft, setDraft] = useState(""); const [address, setAddress] = useState("");
  const [source, setSource] = useState(""); const [phase, setPhase] = useState("idle");
  const [notice, setNotice] = useState(""); const [error, setError] = useState("");
  const [pageProtocol, setPageProtocol] = useState("");
  useEffect(() => { setPageProtocol(window.location.protocol); try { const saved = localStorage.getItem(storageKey); if (saved) { const value = normalizeMaixAddress(saved); setAddress(value); setDraft(value); } } catch { /* Invalid saved configuration stays disconnected. */ } }, []);
  useEffect(() => { if (phase !== "connecting") return; const timeout = setTimeout(() => { setSource(""); setStreamBase(""); setPhase("error"); setError("未能在 10 秒内加载视频，请检查 Maix WiFi 地址、端口和局域网连接。"); }, 10000); return () => clearTimeout(timeout); }, [phase, source]);

  useEffect(() => {
    if (!streamBase) return undefined;
    let active = true, busy = false;
    let current = new AbortController();
    const poll = async () => {
      if (busy || !active) return;
      busy = true; current = new AbortController(); const controller = current;
      const timeout = setTimeout(() => controller.abort(), 2500);
      try {
        const response = await fetch(`${streamBase}/status.json`, { cache: 'no-store', signal: controller.signal });
        if (!response.ok) throw new Error(`Maix 视频状态不可用（HTTP ${response.status}）`);
        validateMaixStreamStatus(await response.json());
        if (active) setSource(`${streamBase}/stream.mjpg`);
      } catch (issue) {
        if (active) { setSource(''); setStreamBase(''); setPhase('error'); setError(issue instanceof Error && issue.name !== 'AbortError' ? issue.message : 'Maix 视频状态请求超时，预览已停止。'); }
      } finally { clearTimeout(timeout); busy = false; }
    };
    void poll(); const interval = setInterval(() => void poll(), 1500);
    return () => { active = false; clearInterval(interval); current.abort(); };
  }, [streamBase]);
  const save = (event: React.FormEvent) => {
    event.preventDefault(); setError(""); setNotice("");
    try { const value = normalizeMaixAddress(draft); setSource(""); setStreamBase(""); setPhase("idle"); setAddress(value); setDraft(value); localStorage.setItem(storageKey, value); setNotice("地址已保存在本机。点击开始预览后才连接视频。"); }
    catch (issue) { setError(issue instanceof Error ? issue.message : "地址无效"); }
  };
  const start = () => { setError(""); setNotice(""); try { setStreamBase(maixStreamUrl(address, window.location.protocol).replace(/\/stream\.mjpg$/, "")); setPhase("connecting"); } catch (issue) { setSource(""); setStreamBase(""); setPhase("error"); setError(issue instanceof Error ? issue.message : "视频地址不可用"); } };
  const stop = () => { setSource(""); setStreamBase(""); setPhase("idle"); setNotice("预览已停止，不再接收视频。"); };
  const failed = () => { setSource(""); setStreamBase(""); setPhase("error"); setError("视频连接中断或格式不兼容，请检查 Maix WiFi 服务后重试。"); };
  const mixedContent = Boolean(address && pageProtocol === "https:" && address.startsWith("http:"));
  return <Card data-section="vision"><CardHeader><CardTitle>MaixCAM Pro 现场实时视频</CardTitle><CardDescription>WiFi 视频直连视觉分析由平台定时调用豆包。本机人脸摄像头不用于现场视频。</CardDescription></CardHeader><CardContent className="maix-video-content"><form className="maix-video-form" onSubmit={save}><Field><FieldLabel htmlFor="maix-wifi-address">视频服务地址（平台视频源或 Maix）</FieldLabel><Input id="maix-wifi-address" value={draft} onChange={(event) => setDraft(event.target.value)} placeholder="http://192.168.1.22:41043" inputMode="url" autoComplete="url" required /></Field><Button variant="outline" type="submit">保存视频地址</Button></form><div className="maix-video-actions"><Button disabled={!address || Boolean(streamBase) || mixedContent} onClick={start}><Play data-icon="inline-start" />开始预览</Button><Button variant="outline" disabled={!streamBase} onClick={stop}><Square data-icon="inline-start" />停止预览</Button><span role="status">{phase === "connecting" ? "正在连接视频…" : phase === "loaded" ? "已收到视频画面 · 未验证检测结论" : phase === "error" ? "视频不可用" : "未播放"}</span></div>{mixedContent && <Alert><AlertTitle>HTTPS 与 HTTP 混合内容受限</AlertTitle><AlertDescription>当前 HTTPS 页面不能加载 HTTP 视频。请在同一局域网的 HTTP 工作台预览，或配置 HTTPS 网关反向代理；此入口不提供公网推流。</AlertDescription></Alert>}{error && <Alert variant="destructive"><AlertTitle>视频不可用</AlertTitle><AlertDescription>{error}</AlertDescription></Alert>}{notice && <p className="muted-note" role="status">{notice}</p>}<div className="maix-video-view">{source ? <img src={source} alt="MaixCAM Pro WiFi 现场视频" onLoad={() => setPhase("loaded")} onError={failed} /> : <div><Video aria-hidden="true" /><strong>视频尚未播放</strong><span>填写平台视频源地址或 Maix 地址并手动开始预览。未连接时不显示替代画面。</span></div>}</div><p className="muted-note">手机或电脑需能够访问 Maix 所在局域网。视频可见不代表检测已完成；播放期间核对 Maix 图像状态，缺失、超过 3 秒或状态接口异常时停止显示。风险结论请查看检测节点状态。离开本页即停止预览。</p></CardContent></Card>;
}
