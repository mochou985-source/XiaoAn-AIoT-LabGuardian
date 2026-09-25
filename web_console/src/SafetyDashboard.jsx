import React, { useCallback, useEffect, useState } from 'react';
import { ArrowClockwise, ArrowRight, BellRinging, Camera, CheckCircle, CloudSlash, Cpu, Info, ShieldCheck, WarningCircle } from '@phosphor-icons/react';
import { qualityLabel, safetyVerdict, sensorValue } from './safetyModel';
import { pendingEventSummary } from './pendingStats';

const eventState = (status) => ({ active: '待确认', acknowledged: '已确认 · 待恢复', recovered: '已恢复' }[status] || '状态未知');
const eventTime = (value) => value ? new Date(Number(value) * 1000).toLocaleString('zh-CN', { hour12: false }) : '时间未提供';
export default function SafetyDashboard({ status, gateway, user, session, onConnect, onSafety, onVision, onLogin, onLearning }) {
  const [feed, setFeed] = useState({ state: 'idle', nodes: [], events: [] });
  const [filter, setFilter] = useState('open');
  const [message, setMessage] = useState('');
  const [pending, setPending] = useState('');
  const [revision, setRevision] = useState(0);
  const base = gateway?.status === 'online' ? gateway.url.replace(/\/+$/, '') : '';
  useEffect(() => {
    if (!base) { setFeed({ state: 'idle', nodes: [], events: [] }); return undefined; }
    let active = true;
    let timer;
    let controller;
    const poll = async () => {
      controller = new AbortController();
      const timeout = setTimeout(() => controller.abort(), 6500);
      try {
        const response = await fetch(`${base}/api/v1/safety/overview`, { cache: 'no-store', signal: controller.signal });
        if (!response.ok) throw new Error(response.status === 404 ? '网关尚未提供安全事件接口' : `安全服务 HTTP ${response.status}`);
        const data = await response.json();
        if (!Array.isArray(data.nodes) || !Array.isArray(data.events)) throw new Error('安全服务数据格式不兼容');
        if (active) setFeed({ ...data, state: 'live', receivedAt: new Date() });
      } catch (error) {
        if (active) setFeed((previous) => ({ ...previous, state: 'error', error: error.name === 'AbortError' ? '安全服务响应超时' : error.message }));
      } finally { clearTimeout(timeout); if (active) timer = setTimeout(poll, 10000); }
    };
    poll();
    return () => { active = false; clearTimeout(timer); controller?.abort(); };
  }, [base, revision]);
  const acknowledge = useCallback(async (event) => {
    if (user.role !== 'teacher' || !user.gatewayToken || feed.state !== 'live') return;
    setPending(event.id); setMessage('');
    try {
      const response = await fetch(`${base}/api/v1/safety/events/${encodeURIComponent(event.id)}/ack`, { method: 'POST', headers: { Authorization: `Bearer ${user.gatewayToken}`, 'Content-Type': 'application/json' }, body: '{}' });
      const data = await response.json();
      if (!response.ok) throw new Error(typeof data.detail === 'string' ? data.detail : `确认失败 HTTP ${response.status}`);
      if (!data.event?.id) throw new Error('没有收到事件确认回执');
      setFeed((previous) => ({ ...previous, events: previous.events.map((item) => item.id === data.event.id ? data.event : item) }));
      setMessage('已确认收到。事件仍需现场处置并等待监测恢复。');
    } catch (error) { setMessage(error.message || '确认未保存，请重试'); }
    finally { setPending(''); }
  }, [base, feed.state, user.role, user.gatewayToken]);
  const verdict = safetyVerdict(status);
  const events = feed.events.filter((event) => filter === 'all' || event.status !== 'recovered');
  const pendingSummary = pendingEventSummary(feed);
  const liveFeed = feed.state === 'live';
  const metrics = [['待处置事件', liveFeed ? pendingSummary.display : '—', '已确认事件仍计入待处置'], ['在线节点', liveFeed ? `${feed.nodes.filter((node) => node.online).length} / ${feed.nodes.length}` : status.connected ? '当前 P4 在线' : '—', '在线不等于传感器有效'], ['当前传感质量', status.connected ? qualityLabel(status.safety?.sensor_quality) : '未获取', '缺测与过期不会显示为正常']];
  return <section className="page-view safety-home">
    <header className="page-heading"><div><span className="section-kicker">实验室安全监管</span><h1>先看现场，再做处置</h1><p>环境监测、视觉证据与事件跟进；实验指导在需要时进入。</p></div><button className="secondary" onClick={() => setRevision((n) => n + 1)}><ArrowClockwise size={17} />刷新事件</button></header>
    <section className={`safety-verdict ${verdict.tone}`} aria-labelledby="safety-verdict-title"><ShieldCheck size={29} /><div><span>{status.sourceLabel}</span><h2 id="safety-verdict-title">{verdict.title}</h2><p>{verdict.detail}</p></div><button className="secondary" onClick={status.connected ? onSafety : onConnect}>{status.connected ? '查看监测详情' : '连接现场设备'}<ArrowRight size={17} /></button></section>
    <div className="safety-summary-grid">{metrics.map(([title, value, note]) => <article key={title}><span>{title}</span><strong>{value}</strong><small>{note}</small></article>)}</div>
    <div className="safety-operations-grid"><section className="panel incident-panel"><header className="safety-panel-header"><div><span className="section-kicker">事件跟进</span><h2>待处置与恢复记录</h2></div><label className="safety-filter">显示<select value={filter} onChange={(event) => setFilter(event.target.value)}><option value="open">待处置</option><option value="all">全部记录</option></select></label></header>
      <p className="safety-explainer"><Info size={16} />“确认收到”只记录责任人，不能清除硬件告警或直接解除风险。</p>
      {liveFeed && pendingSummary.truncated && <p className="safety-inline-warning" role="status">当前列表仅显示部分记录；待处置总数为{pendingSummary.exact ? '网关完整统计' : '当前可见记录的下限'}，确认后仍需跟进恢复。</p>}
      {message && <p className="safety-message" role="status">{message}</p>}
      {!liveFeed && <div className="safety-inline-warning" role="status"><CloudSlash size={18} />{feed.state === 'error' ? `${feed.error}；下面保留的事件为末次记录。` : '尚未连接安全事件服务，无法判断有无待处置事件。'}</div>}
      {events.length ? <div className="incident-list">{events.map((event) => <article key={event.id} className="incident-row"><span className={`safety-tag ${event.status === 'recovered' ? 'muted' : event.severity === 'danger' ? 'danger' : 'warning'}`}>{event.status === 'recovered' ? '恢复' : event.severity === 'danger' ? '告警' : '复核'}</span><div><h3>{event.title}</h3><p>{event.detail}</p><small>{event.node_id} · {eventTime(event.created_at)}</small><span className="incident-state">{eventState(event.status)}{event.acknowledged_by ? ` · ${event.acknowledged_by}` : ''}</span></div>{event.status === 'active' && <button className="secondary" disabled={Boolean(pending) || !liveFeed || user.role !== 'teacher' || !user.gatewayToken} onClick={() => acknowledge(event)}>{pending === event.id ? '正在保存' : '确认收到'}</button>}</article>)}</div> : <div className="safety-empty"><BellRinging size={30} /><h3>{liveFeed ? '当前列表没有事件' : '事件状态尚未获取'}</h3><p>{liveFeed ? '这里只反映服务已接收的记录，仍需核对设备在线和监测完整性。' : '连接网关后显示真实事件；当前不会生成示例告警。'}</p></div>}
      {user.role !== 'teacher' && <button className="safety-text-action" onClick={onLogin}>登录教师账号处理事件 <ArrowRight size={15} /></button>}
    </section><aside className="safety-monitor-stack"><section className="panel"><header className="safety-panel-header"><h2>当前工位监测</h2><Cpu size={20} /></header><dl className="safety-readings">{[['温度', 'temperature', '°C', 1], ['湿度', 'humidity', '%', 1], ['eCO₂估算', 'co2_ppm', 'ppm', 0], ['TVOC', 'tvoc_ppb', 'ppb', 0], ['烟雾原始值', 'smoke_raw', '', 0]].map(([label, key, unit, digits]) => <div key={key}><dt>{label}</dt><dd>{sensorValue(status, key, unit, digits)}</dd></div>)}</dl><p className="safety-footnote">eCO₂不等同于真实CO₂测量；通道质量未提供时，数值仅供核查。</p></section><section className="panel"><header className="safety-panel-header"><h2>MaixCAM Pro 视觉</h2><Camera size={20} /></header><strong className="safety-vision-status">{status.connected && status.vision?.ready === true ? '收到视觉节点状态' : '尚未验证视觉节点'}</strong><p className="safety-footnote">{status.vision?.status || '未收到视觉质量与时效信息'} · 仅 MaixCAM Pro 检测现场风险；P4 摄像头仅用于人脸识别。</p><button className="secondary" onClick={onVision}>查看现场证据</button></section></aside></div>
    <section className="learning-secondary"><div><span className="section-kicker">实验指导</span><h2>{session ? session.title : '需要实验帮助时，进入实验工作台'}</h2><p>保留课程、知识检索、AI问答、数据记录和报告功能。</p></div><button className="secondary" onClick={onLearning}>{session ? '继续实验' : '进入实验指导'}<ArrowRight size={17} /></button></section>
  </section>;
}
