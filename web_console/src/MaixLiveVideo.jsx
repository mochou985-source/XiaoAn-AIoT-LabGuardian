import React, { useEffect, useState } from 'react';
import { Play, Stop, VideoCamera } from '@phosphor-icons/react';
import { normalizeMaixAddress, maixStreamUrl, validateMaixStreamStatus } from './maixStream';

const storageKey = 'labguardian.maix.wifi.video';
export default function MaixLiveVideo() {
  const [streamBase, setStreamBase] = useState('');
  const [draft, setDraft] = useState('');
  const [address, setAddress] = useState('');
  const [source, setSource] = useState('');
  const [phase, setPhase] = useState('idle');
  const [notice, setNotice] = useState('');
  const [error, setError] = useState('');
  useEffect(() => { try { const saved = localStorage.getItem(storageKey); if (saved) { const value = normalizeMaixAddress(saved); setAddress(value); setDraft(value); } } catch { /* Invalid saved configuration remains disconnected. */ } }, []);
  useEffect(() => {
    if (phase !== 'connecting') return undefined;
    const timeout = setTimeout(() => { setSource(''); setStreamBase(''); setPhase('error'); setError('未能在 10 秒内加载视频，请检查 Maix WiFi 地址、端口和局域网连接。'); }, 10000);
    return () => clearTimeout(timeout);
  }, [phase, source]);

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
  const save = (event) => {
    event.preventDefault(); setError(''); setNotice('');
    try { const value = normalizeMaixAddress(draft); setSource(''); setStreamBase(''); setPhase('idle'); setAddress(value); setDraft(value); localStorage.setItem(storageKey, value); setNotice('地址已保存在本机。点击开始预览后才连接视频。'); }
    catch (issue) { setError(issue.message); }
  };
  const start = () => {
    setError(''); setNotice('');
    try { setStreamBase(maixStreamUrl(address, window.location.protocol).replace(/\/stream\.mjpg$/, '')); setPhase('connecting'); }
    catch (issue) { setSource(''); setStreamBase(''); setPhase('error'); setError(issue.message); }
  };
  const stop = () => { setSource(''); setStreamBase(''); setPhase('idle'); setNotice('预览已停止，不再接收视频。'); };
  const failed = () => { setSource(''); setStreamBase(''); setPhase('error'); setError('视频连接中断或格式不兼容，请检查 Maix WiFi 服务后重试。'); };
  const mixedContent = Boolean(address && window.location.protocol === 'https:' && address.startsWith('http:'));
  return <section className="panel maix-video-panel" aria-labelledby="maix-video-title"><header className="safety-panel-header"><div><span className="section-kicker">MAIXCAM PRO / WIFI</span><h2 id="maix-video-title">现场实时视频</h2></div><VideoCamera size={23} /></header><p className="maix-video-description">通过 MaixCAM Pro 的 WiFi 直接查看现场。视觉分析由平台定时调用豆包，本机人脸摄像头不用于现场视频。</p><form className="maix-video-form" onSubmit={save}><label htmlFor="maix-wifi-address">视频服务地址（平台视频源或 Maix）<input id="maix-wifi-address" value={draft} onChange={(event) => setDraft(event.target.value)} placeholder="http://192.168.1.22:41043" inputMode="url" autoComplete="url" required /></label><button className="secondary" type="submit">保存视频地址</button></form><div className="maix-video-actions"><button type="button" className="solid-primary" disabled={!address || Boolean(streamBase) || mixedContent} onClick={start}><Play size={16} />开始预览</button><button type="button" className="secondary" disabled={!streamBase} onClick={stop}><Stop size={16} />停止预览</button><span role="status">{phase === 'connecting' ? '正在连接视频…' : phase === 'loaded' ? '已收到视频画面 · 未验证检测结论' : phase === 'error' ? '视频不可用' : '未播放'}</span></div>{mixedContent && <p className="maix-video-notice" role="alert">当前 HTTPS 页面不能加载 HTTP 视频。请在同一局域网的 HTTP 工作台预览，或配置 HTTPS 网关反向代理；此入口不提供公网推流。</p>}{error && <p className="maix-video-error" role="alert">{error}</p>}{notice && <p className="maix-video-notice" role="status">{notice}</p>}<div className="maix-video-view">{source ? <img src={source} alt="MaixCAM Pro WiFi 现场视频" onLoad={() => setPhase('loaded')} onError={failed} /> : <div><VideoCamera size={34} /><strong>视频尚未播放</strong><span>填写平台视频源地址或 Maix 地址并手动开始预览。未连接时不显示替代画面。</span></div>}</div><p className="maix-video-footnote">手机或电脑需能够访问 Maix 所在局域网。视频可见不代表检测已完成；播放期间核对 Maix 图像状态，缺失、超过 3 秒或状态接口异常时停止显示。风险结论请查看检测节点状态。离开本页即停止预览。</p></section>;
}
