import React, { useEffect, useMemo, useRef, useState } from 'react';
import { createRoot } from 'react-dom/client';
import QRCode from 'qrcode';
import {
  ActivityIcon as Activity, ArrowClockwise, ArrowLeft, ArrowRight, BellRinging, BookBookmark,
  BookOpenText, Broadcast, Camera, CaretRight, ChartLine, Check, CheckCircle,
  Clock, CloudCheck, CloudSlash, Copy, Cpu, Database, DoorOpen, DownloadSimple,
  Drop, Fan, FileText, Fingerprint, Flask, Gauge, GraduationCap, HardDrives,
  HouseLine, IdentificationCard, Image, Info, Key, LinkSimple, ListChecks,
  LockKey, MagnifyingGlass, Network, NotePencil, Notebook, Play, Plus, Pulse,
  Printer, QrCode, Robot, Rows, ShieldCheck, SignIn, SignOut, SlidersHorizontal, Sparkle, Student,
  Thermometer, TrendUp, UserCircle, UserPlus, UsersThree, WarningCircle, WaveSine,
  WifiHigh, Wind, X,
} from '@phosphor-icons/react';
import {
  CartesianGrid, Legend, Line, LineChart, ReferenceLine, ResponsiveContainer,
  Tooltip, XAxis, YAxis,
} from 'recharts';
import { instrumentProvider } from './instrumentProvider';
import { experimentTemplates, findKnowledgeCard, findTemplate, knowledgeCards } from './knowledgeBase';
import { makeUnavailableStatus, normalizeBaseUrl, p4Gateway } from './p4Gateway';
import {
  accountToSessionUser, getPublicAccounts,
} from './accountStore';
import {
  createGatewayAccount, listGatewayAccounts,
  loginGatewayAccount, setGatewayAccountEnabled, getGatewayAuthStatus,
} from './gatewayAccounts';
import SafetyDashboard from './SafetyDashboard';
import MaixLiveVideo from './MaixLiveVideo';
import { readAssistantStream } from './assistantStream';
import { safetyVerdict, canSendPhysicalCommand, qualityLabel } from './safetyModel';
function hasFreshVision(status) {
  const v=status?.vision;
  return status?.state==='live' && !status.stale && v?.ready===true && Number.isFinite(v.age_ms) && v.age_ms>=0 && v.age_ms<30000;
}
import './styles.css';

const navItems = [
  { id: 'overview', label: '安全总览', icon: ShieldCheck },
  { id: 'safety', label: '监测与处置', icon: Activity },
  { id: 'records', label: '事件与报告', icon: Notebook },
  { id: 'experiments', label: '实验指导', icon: Flask },
  { id: 'research', label: '小安 AI', icon: Robot },
  { id: 'system', label: '设备与权限', icon: Cpu },
];

const APP_STATE_KEY = 'labguardian.web.state.v4';
const APP_STATE_VERSION = 4;
const LAN_GATEWAY_URL = 'http://labguardian-gateway.local:8000';
const LAN_GATEWAY_IPV4_FALLBACK = 'http://10.56.59.128:8000';
const guestUser = { name: '访客', account: '', role: 'guest', group: '', nodeId: '', nodeLabel: '', sessionLevel: 'none' };

try {
  const params = new URLSearchParams(window.location.search);
  if (params.has('reset')) {
    window.localStorage.removeItem(APP_STATE_KEY);
    params.delete('reset');
    const query = params.toString();
    window.history.replaceState(null, '', `${window.location.pathname}${query ? `?${query}` : ''}${window.location.hash}`);
  }
} catch {}

const asArray = (value, fallback = []) => Array.isArray(value) ? value : fallback;

const normalizeSession = (session, owner = guestUser) => {
  if (!session || typeof session !== 'object') return null;
  const template = findTemplate(session.templateId) || experimentTemplates.find((item) => item.id !== 'blank') || experimentTemplates[0];
  const steps = asArray(session.steps, template?.steps || []).filter(Boolean);
  if (!steps.length) return null;
  const dataSources = asArray(session.dataSources, template?.dataSources || ['manual']);
  const dataFields = asArray(session.dataFields, template?.dataFields || ['观察现象']);
  const instruments = asArray(session.instruments, template?.instruments || []);
  const linkedKnowledgeIds = asArray(session.linkedKnowledgeIds, template?.linkedKnowledgeIds || []);
  const currentStep = Math.max(0, Math.min(steps.length - 1, Number(session.currentStep) || 0));
  const completedSteps = asArray(session.completedSteps)
    .map((item) => Number(item))
    .filter((item) => Number.isInteger(item) && item >= 0 && item < steps.length);
  return {
    id: typeof session.id === 'string' && session.id ? session.id : `EXP-${Date.now().toString(36).toUpperCase()}`,
    templateId: session.templateId || template?.id || 'blank',
    title: typeof session.title === 'string' && session.title ? session.title : template?.title || '未命名实验',
    category: session.category || template?.category || '通用',
    goal: typeof session.goal === 'string' ? session.goal : template?.goal || '',
    duration: Number.isFinite(Number(session.duration)) ? Number(session.duration) : template?.duration || 45,
    instruments,
    steps,
    dataSources,
    dataFields,
    analysisType: session.analysisType || template?.analysisType || '',
    recordSchema: asArray(session.recordSchema, template?.recordSchema || []),
    linkedKnowledgeIds,
    currentStep,
    completedSteps,
    startedAt: session.startedAt || new Date().toISOString(),
    owner: session.owner && typeof session.owner === 'object'
      ? { name: session.owner.name || owner.name || '未登录学生', account: session.owner.account || owner.account || '' }
      : { name: owner.name || '未登录学生', account: owner.account || '' },
    status: session.status === 'completed' ? 'completed' : 'active',
  };
};

const makeSession = (template, owner = guestUser) => normalizeSession({
  id: `EXP-${Date.now().toString(36).toUpperCase()}`,
  templateId: template.id,
  title: template.title,
  category: template.category,
  goal: template.goal,
  duration: template.duration,
  instruments: template.instruments,
  steps: template.steps,
  dataSources: template.dataSources,
  dataFields: template.dataFields,
  analysisType: template.analysisType || '',
  recordSchema: Array.isArray(template.recordSchema) ? template.recordSchema : [],
  linkedKnowledgeIds: template.linkedKnowledgeIds,
  currentStep: 0,
  completedSteps: [],
  startedAt: new Date().toISOString(),
  owner: { name: owner.name, account: owner.account },
  status: 'active',
}, owner);

const isValidSession = (session) => Boolean(
  session && typeof session === 'object' && typeof session.id === 'string'
  && typeof session.title === 'string' && Array.isArray(session.steps) && session.steps.length > 0
  && Array.isArray(session.dataSources) && Array.isArray(session.dataFields),
);

const loadAppState = () => {
  const fallback = { version: APP_STATE_VERSION, user: guestUser, session: null, records: [], events: [], archives: [], reportNotes: {} };
  try {
    const raw = window.localStorage.getItem(APP_STATE_KEY);
    if (!raw) return fallback;
    const saved = JSON.parse(raw);
    if (saved?.version !== APP_STATE_VERSION) return fallback;
    return {
      ...fallback,
      user: saved.user && ['student', 'teacher'].includes(saved.user.role) && saved.user.nodeId ? saved.user : guestUser,
      session: isValidSession(saved.session) ? normalizeSession(saved.session, saved.user || guestUser) : normalizeSession(saved.session, saved.user || guestUser),
      records: Array.isArray(saved.records) ? saved.records.slice(-300) : [],
      events: Array.isArray(saved.events) ? saved.events.slice(0, 100) : [],
      archives: Array.isArray(saved.archives) ? saved.archives.slice(0, 20) : [],
      reportNotes: saved.reportNotes && typeof saved.reportNotes === 'object' ? saved.reportNotes : {},
    };
  } catch {
    return fallback;
  }
};

const restoredAppState = loadAppState();
const initialSnapshot = instrumentProvider.getSnapshot(1000);
const hasNumericValue = (value) => value !== null && value !== undefined && value !== '' && Number.isFinite(Number(value));
const fmt = (value, digits = 1) => hasNumericValue(value) ? Number(value).toFixed(digits) : '—';
const percent = (value) => hasNumericValue(value) ? `${Math.round(Math.max(0, Math.min(1, Number(value))) * 100)}%` : '—';
const clockLabel = (date = new Date()) => date.toLocaleTimeString('zh-CN', { hour12: false, hour: '2-digit', minute: '2-digit' });
const uid = (prefix) => `${prefix}-${globalThis.crypto?.randomUUID?.() || `${Date.now()}-${Math.random().toString(16).slice(2)}`}`;

const escapeHtml = (value) => String(value ?? '').replace(/[&<>'"]/g, (char) => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', "'": '&#39;', '"': '&quot;' }[char]));

function calculateExperiment(session, records) {
  if (session?.analysisType !== 'pendulum-g') return null;
  const trials = records.filter((item) => !item.example && item.kind === 'trial' && item.values)
    .map((item) => {
      const lengthCm = Number(item.values.length_cm);
      const cycles = Number(item.values.cycles);
      const totalTime = Number(item.values.total_time_s);
      if (!(lengthCm > 0 && cycles > 0 && totalTime > 0)) return null;
      const period = totalTime / cycles;
      const g = 4 * Math.PI * Math.PI * (lengthCm / 100) / (period * period);
      return { ...item, lengthCm, cycles, totalTime, period, g };
    }).filter(Boolean);
  if (!trials.length) return { title: '自动计算', empty: '录入至少一组摆长、周期数和总时间后，系统才会计算重力加速度。' };
  const meanG = trials.reduce((sum, item) => sum + item.g, 0) / trials.length;
  const meanPeriod = trials.reduce((sum, item) => sum + item.period, 0) / trials.length;
  const relativeError = Math.abs(meanG - 9.80) / 9.80 * 100;
  return {
    title: '单摆计算结果', trials, meanG, meanPeriod, relativeError,
    summary: `共 ${trials.length} 组有效数据，平均周期 ${meanPeriod.toFixed(3)} s，重力加速度计算值 ${meanG.toFixed(3)} m/s²，相对 9.80 m/s² 的偏差 ${relativeError.toFixed(2)}%。`,
    method: '计算使用 g = 4π²L / T²；其中 L 为摆长（m），T = 总时间 / 周期数。结果只由本次录入数据生成。',
  };
}

function useModalLifecycle(onClose) {
  const modalRef = useRef(null);
  const closeRef = useRef(onClose);
  closeRef.current = onClose;
  useEffect(() => {
    const previous = document.activeElement;
    const originalOverflow = document.body.style.overflow;
    document.body.style.overflow = 'hidden';
    const focusable = () => [...(modalRef.current?.querySelectorAll('button:not([disabled]), input:not([disabled]), select:not([disabled]), textarea:not([disabled]), [href], [tabindex]:not([tabindex="-1"])') || [])];
    window.setTimeout(() => focusable()[0]?.focus(), 0);
    const keydown = (event) => {
      if (event.key === 'Escape') { event.preventDefault(); closeRef.current(); return; }
      if (event.key !== 'Tab') return;
      const items = focusable();
      if (!items.length) return;
      const first = items[0];
      const last = items[items.length - 1];
      if (event.shiftKey && document.activeElement === first) { event.preventDefault(); last.focus(); }
      else if (!event.shiftKey && document.activeElement === last) { event.preventDefault(); first.focus(); }
    };
    document.addEventListener('keydown', keydown);
    return () => {
      document.removeEventListener('keydown', keydown);
      document.body.style.overflow = originalOverflow;
      previous?.focus?.();
    };
  }, []);
  return modalRef;
}

function App() {
  const [activeView, setActiveView] = useState('overview');
  const [experimentTab, setExperimentTab] = useState('active');
  const [safetyTab, setSafetyTab] = useState('现场状态');
  const [recordTab, setRecordTab] = useState('安全日报');
  const [systemTab, setSystemTab] = useState('设备状态');
  const [user, setUser] = useState(restoredAppState.user);
  const [session, setSession] = useState(restoredAppState.session);
  const [snapshot, setSnapshot] = useState(initialSnapshot);
  const [records, setRecords] = useState(restoredAppState.records);
  const [events, setEvents] = useState(restoredAppState.events);
  const [archives, setArchives] = useState(restoredAppState.archives);
  const [reportNotes, setReportNotes] = useState(restoredAppState.reportNotes);
  const [p4Status, setP4Status] = useState(null);
  const [environmentHistory, setEnvironmentHistory] = useState([]);
  const [sampling, setSampling] = useState(false);
  const [progress, setProgress] = useState(0);
  const [notice, setNoticeState] = useState({ text: '', tone: 'success' });
  const setNotice = (text, tone = 'success') => setNoticeState({ text, tone });
  const [newExperimentOpen, setNewExperimentOpen] = useState(false);
  const [connectionOpen, setConnectionOpen] = useState(false);
  const [identityOpen, setIdentityOpen] = useState(false);
  const [actionRequest, setActionRequest] = useState(null);
  const [qrDataUrl, setQrDataUrl] = useState('');
  const [p4Revision, setP4Revision] = useState(0);
  const [privateGateway, setPrivateGateway] = useState({
    url: LAN_GATEWAY_URL, status: 'not_configured', latency: null, model: 'Qwen3-4B · 本地非思考模式',
  });
  const [assistantReply, setAssistantReply] = useState({ status: 'idle', question: '', answer: '', references: [] });
  const [researchReply, setResearchReply] = useState({ status: 'idle', think: false, messages: [], localReferences: [], webSources: [], engine: '' });
  const [accounts, setAccounts] = useState([]);
  const [gatewayAuth, setGatewayAuth] = useState({ initialized: null });
  const [authClock, setAuthClock] = useState(() => Date.now());
  const [assistantContextState, setAssistantContextState] = useState('未同步');
  const seenFaceEventRef = useRef('');
  const assistantAbortRef = useRef(null);
  useEffect(() => () => assistantAbortRef.current?.abort(), [session?.id, session?.currentStep, user.account]);
  const instrument = useMemo(() => instrumentProvider.getInstrumentInfo(), []);
  const gatewayAccountUrl = privateGateway.url
    || (window.location.port === '8000' ? window.location.origin : LAN_GATEWAY_URL);

  const role = user.role;
  const teacherAdminAuthenticated = role === 'teacher' && ['local_verified', 'server_verified'].includes(user.sessionLevel);
  const teacherVerified = role === 'teacher' && (
    user.sessionLevel === 'server_verified'
    || (user.sessionLevel === 'local_verified' && Number(user.controlUntil) > authClock)
  );
  const p4BaseUrl = p4Gateway.getBaseUrl();
  const shareUrl = p4Gateway.getShareUrl();
  const live = Boolean(p4Status?.connected);
  const currentNodeId = p4Status?.node?.id || (live ? p4BaseUrl : '') || (role === 'student' ? user.nodeId : '') || '';
  const currentNodeLabel = p4Status?.node?.name || (role === 'student' ? user.nodeLabel : '') || (currentNodeId ? `P4 ${currentNodeId.slice(-6)}` : '尚未绑定 P4');
  const publicAccounts = getPublicAccounts(accounts);
  const visibleAccounts = teacherAdminAuthenticated ? publicAccounts : publicAccounts.filter((item) => item.role === 'teacher' || item.nodeId === currentNodeId);
  const accessibleSession = role === 'teacher' && teacherAdminAuthenticated
    ? session
    : role === 'student' && session?.owner?.account === user.account
      ? session
      : null;
  const accessibleRecords = accessibleSession ? records.filter((item) => item.sessionId === accessibleSession.id) : [];
  const accessibleEvents = accessibleSession ? events.filter((item) => item.sessionId === accessibleSession.id) : [];
  const latestFormalRecord = [...accessibleRecords].reverse().find((item) => !item.example);
  const assistantContext = accessibleSession ? {
    schema: 'labguardian.experiment.context.v1',
    session_id: accessibleSession.id,
    experiment: accessibleSession.title,
    goal: accessibleSession.goal,
    stage: `第 ${accessibleSession.currentStep + 1}/${accessibleSession.steps.length} 步：${accessibleSession.steps[accessibleSession.currentStep] || '待确认'}`,
    components: accessibleSession.instruments.join('、'),
    target_parameters: accessibleSession.dataFields.join('、'),
    measurement: latestFormalRecord
      ? `${latestFormalRecord.label}：${latestFormalRecord.value}（${latestFormalRecord.time}，${latestFormalRecord.step}）`
      : '尚无正式测量记录',
    pending_question: '',
  } : null;
  const assistantContextSignature = assistantContext ? JSON.stringify(assistantContext) : '';

  const refreshGatewayAccounts = async (token = user.gatewayToken || '') => {
    const payload = await listGatewayAccounts(gatewayAccountUrl, '', token);
    setAccounts(Array.isArray(payload.accounts) ? payload.accounts : []);
    return payload.accounts || [];
  };

  useEffect(() => {
    let cancelled = false;
    getGatewayAuthStatus(gatewayAccountUrl)
      .then((payload) => { if (!cancelled) setGatewayAuth(payload); })
      .catch(() => { if (!cancelled) setGatewayAuth({ initialized: null }); });
    return () => { cancelled = true; };
  }, [gatewayAccountUrl]);

  useEffect(() => {
    if (user.role !== 'teacher' || !user.gatewayToken) { setAccounts([]); return; }
    refreshGatewayAccounts(user.gatewayToken).catch(() => setAccounts([]));
  }, [gatewayAccountUrl, user.gatewayToken, user.role]);

  useEffect(() => {
    try {
      window.localStorage.setItem(APP_STATE_KEY, JSON.stringify({
        version: APP_STATE_VERSION,
        user,
        session,
        records: records.slice(-300),
        events: events.slice(0, 100),
        archives: archives.slice(0, 20),
        reportNotes,
      }));
    } catch {
      setNotice('本地保存空间不足，请先导出并归档旧实验', 'error');
    }
  }, [user, session, records, events, archives, reportNotes]);

  useEffect(() => {
    const timer = window.setInterval(() => setAuthClock(Date.now()), 15000);
    return () => window.clearInterval(timer);
  }, []);

  useEffect(() => {
    if (systemTab === '节点管理' && !teacherAdminAuthenticated) {
      setSystemTab('我的账号');
    }
  }, [systemTab, teacherAdminAuthenticated]);

  useEffect(() => {
    let active = true;
    let timer;
    let failureCount = 0;
    const update = async () => {
      const next = await p4Gateway.getStatus();
      if (!active) return;
      const incomingNodeId = next?.node?.id || p4Gateway.getBaseUrl();
      if (next.connected && user.role === 'student' && user.nodeId && incomingNodeId !== user.nodeId) {
        setP4Status(makeUnavailableStatus({
          state: 'identity_mismatch',
          sourceLabel: '当前账号不属于这台 P4',
          error: `账号绑定 ${user.nodeLabel || user.nodeId}，当前连接为 ${next.node?.name || incomingNodeId}`,
          node: next.node,
        }));
        failureCount += 1;
        timer = window.setTimeout(update, 10000);
        return;
      }
      setP4Status(next);
      if (next.connected) {
        failureCount = 0;
        setEnvironmentHistory((items) => [...items.slice(-119), {
          timestamp: Date.now(),
          time: clockLabel(next.lastUpdated || new Date()),
          temperature: next.temperature,
          humidity: next.humidity,
          tvoc: next.tvoc_ppb,
          co2: next.co2_ppm,
          smoke: next.smoke_raw,
        }]);
      } else {
        failureCount += 1;
      }
      const retryMs = next.connected ? 2500 : Math.min(30000, 2500 * (2 ** Math.min(failureCount, 4)));
      timer = window.setTimeout(update, retryMs);
    };
    update();
    return () => { active = false; window.clearTimeout(timer); };
  }, [p4Revision, user.nodeId, user.role]);

  /* The Web workbench and P4 voice Agent share one experiment session.  Save
   * is debounced while students edit; an unavailable P4 is never shown as a
   * successful sync. */
  useEffect(() => {
    if (!live || !assistantContextSignature) {
      setAssistantContextState(assistantContextSignature ? '待连接 P4' : '无进行中的实验');
      return undefined;
    }
    setAssistantContextState('同步中');
    let cancelled = false;
    const timer = window.setTimeout(() => {
      p4Gateway.syncExperimentContext(JSON.parse(assistantContextSignature))
        .then(() => { if (!cancelled) setAssistantContextState('已同步到小安'); })
        .catch(() => { if (!cancelled) setAssistantContextState('同步失败，已保存在本机'); });
    }, 700);
    return () => { cancelled = true; window.clearTimeout(timer); };
  }, [assistantContextSignature, live, p4BaseUrl]);

  useEffect(() => {
    if (!/^https?:\/\//.test(shareUrl) || shareUrl.includes('请填写')) {
      setQrDataUrl('');
      return;
    }
    QRCode.toDataURL(shareUrl, {
      width: 240, margin: 1, errorCorrectionLevel: 'M',
      color: { dark: '#173d48', light: '#f7f5ef' },
    }).then(setQrDataUrl).catch(() => setQrDataUrl(''));
  }, [shareUrl, p4Revision]);

  useEffect(() => {
    if (!notice.text) return undefined;
    const timer = window.setTimeout(() => setNotice(''), 3000);
    return () => window.clearTimeout(timer);
  }, [notice.text]);

  useEffect(() => { window.scrollTo({ top: 0, behavior: 'auto' }); }, [activeView]);

  const addEvent = (type, title, detail, sessionId = session?.id || null) => setEvents((items) => [{ id: uid('EV'), sessionId, time: clockLabel(), type, title, detail }, ...items].slice(0, 100));

  useEffect(() => {
    const event = p4Status?.identity_event;
    if (!live || !event?.boot_id || !event?.seq) return;
    const key = String(event.boot_id) + ':' + String(event.seq);
    if (seenFaceEventRef.current === key) return;
    seenFaceEventRef.current = key;
    if (event.age_ms < 0 || event.age_ms > 60000) return;
    const title = event.authorized ? 'P4 门禁验证通过' : 'P4 门禁验证拒绝';
    const detail = event.authorized
      ? '现场识别：' + (event.name || '已注册人员') + ' · 置信度 ' + Math.round(Number(event.confidence || 0) * 100) + '%'
      : '现场识别：未注册人员 · 置信度 ' + Math.round(Number(event.confidence || 0) * 100) + '%';
    addEvent(event.authorized ? 'access' : 'access_denied', title, detail, null);
  }, [live, p4Status?.identity_event?.boot_id, p4Status?.identity_event?.seq]);

  const requestCreateExperiment = (templateId = 'pendulum') => {
    if (role === 'guest') {
      setIdentityOpen(true);
      setNotice('先登录学生或教师会话，再创建实验', 'info');
      return;
    }
    setNewExperimentOpen(templateId);
  };

  const createExperiment = (draft) => {
    const template = { ...findTemplate(draft.templateId), ...draft };
    if (!Array.isArray(template.steps) || template.steps.length === 0) {
      setNotice('至少保留一个实验步骤', 'info');
      return;
    }
    if (session) {
      setArchives((items) => [{
        session: { ...session, status: session.status === 'completed' ? 'completed' : 'archived' },
        records: records.filter((item) => item.sessionId === session.id),
        events: events.filter((item) => item.sessionId === session.id),
        reportNotes: reportNotes[session.id] || {},
        archivedAt: new Date().toISOString(),
      }, ...items].slice(0, 20));
    }
    const next = makeSession(template, user);
    setSession(next);
    setRecords([]);
    setEvents([{ id: uid('EV'), sessionId: next.id, time: clockLabel(), type: 'experiment', title: `创建实验：${next.title}`, detail: `${next.category} · ${next.steps.length} 个步骤 · ${next.linkedKnowledgeIds.length} 张知识卡` }]);
    setNewExperimentOpen(false);
    setExperimentTab('当前实验');
    setActiveView('experiments');
    setNotice('新实验会话已创建');
  };

  const selectExperimentStep = (index) => {
    if (!session || index < 0 || index >= session.steps.length) return;
    setSession((current) => ({ ...current, currentStep: index }));
  };

  const completeCurrentStep = () => {
    if (!session) return;
    const completed = new Set(session.completedSteps || []);
    completed.add(session.currentStep);
    const last = session.currentStep === session.steps.length - 1;
    setSession((current) => ({
      ...current,
      completedSteps: [...completed].sort((a, b) => a - b),
      currentStep: last ? current.currentStep : current.currentStep + 1,
      status: last ? 'completed' : 'active',
      completedAt: last ? new Date().toISOString() : current.completedAt,
    }));
    addEvent('step', `完成步骤：${session.steps[session.currentStep]}`, last ? '实验步骤已全部完成，可检查并生成报告' : '进度已保存，可随时返回修改');
    setNotice(last ? '全部步骤已完成，请检查并生成报告' : '本步已保存，已进入下一步');
  };

  const finishExperiment = () => {
    if (!session) return;
    const allDone = (session.completedSteps || []).length === session.steps.length;
    setArchives((items) => [{
      session: { ...session, status: allDone ? 'completed' : 'archived', completedAt: session.completedAt || new Date().toISOString() },
      records: records.filter((item) => item.sessionId === session.id),
      events: events.filter((item) => item.sessionId === session.id),
      reportNotes: reportNotes[session.id] || {},
      archivedAt: new Date().toISOString(),
    }, ...items].slice(0, 20));
    setSession(null);
    setRecords([]);
    setEvents([]);
    setActiveView('overview');
    setNotice(allDone ? '实验已全部完成并归档，可在「记录与报告」查看' : '实验已提前结束并归档，已有数据不会丢失', allDone ? 'success' : 'info');
  };

  const startSampling = async () => {
    if (sampling || !session) return;
    setSampling(true);
    setProgress(0);
    try {
      const next = await instrumentProvider.startAcquisition({ frequency: 1000, onProgress: setProgress });
      setSnapshot(next);
      const record = {
        id: uid('M'),
        sessionId: session.id,
        time: next.capturedAt.toLocaleTimeString('zh-CN', { hour12: false }),
        step: session.steps[session.currentStep],
        label: '双通道波形',
        value: `${fmt(next.metrics.gainDb, 2)} dB / ${fmt(next.metrics.phase, 1)}°`,
        source: instrument.name,
        status: instrument.kind === 'mock' ? '示例' : '有效',
        example: instrument.kind === 'mock',
      };
      setRecords((items) => [...items.slice(-299), record]);
      addEvent('measurement', instrument.kind === 'mock' ? '示例波形已生成' : '新测量已写入实验记录', `${record.source} · ${record.value}`);
      setNotice(instrument.kind === 'mock' ? '示例采样完成，不会计入正式实验报告' : '采样完成，测量与曲线已保存');
    } catch (error) {
      setNotice(`采样失败：${error.message}`, 'error');
    } finally {
      setSampling(false);
    }
  };

  const recordManualValue = (field, value) => {
    if (!session || !field || !value) return;
    const record = {
      id: uid('M'),
      sessionId: session.id,
      time: new Date().toLocaleTimeString('zh-CN', { hour12: false }),
      step: session.steps[session.currentStep], label: field, value, source: '学生手动记录', status: '待复核',
    };
    setRecords((items) => [...items.slice(-299), record]);
    addEvent('measurement', `记录数据：${field}`, value);
    setNotice('数据已写入当前实验');
  };

  const recordExperimentTrial = (values) => {
    if (!session || !values || typeof values !== 'object') return;
    const schema = Array.isArray(session.recordSchema) ? session.recordSchema : [];
    const summary = schema.map((field) => {
      const value = values[field.id];
      if (value === undefined || value === null || value === '') return null;
      return `${field.label}${field.unit ? ` ${value} ${field.unit}` : `：${value}`}`;
    }).filter(Boolean).join('；');
    if (!summary) return;
    const record = {
      id: uid('M'), kind: 'trial', values: { ...values },
      sessionId: session.id,
      time: new Date().toLocaleTimeString('zh-CN', { hour12: false }),
      step: session.steps[session.currentStep], label: `第 ${records.filter((item) => item.kind === 'trial').length + 1} 组数据`,
      value: summary, source: '学生手动记录', status: '待复核',
    };
    setRecords((items) => [...items.slice(-299), record]);
    addEvent('measurement', '记录一组实验数据', summary);
    setNotice('本组数据已保存，自动计算已更新');
  };

  const connectP4 = async (url) => {
    const status = await p4Gateway.testConnection(url);
    const detectedNodeId = status?.node?.id || p4Gateway.getBaseUrl();
    if (user.role === 'student' && user.nodeId && user.nodeId !== detectedNodeId) {
      p4Gateway.forget();
      throw new Error(`当前账号固定绑定 ${user.nodeLabel || user.nodeId}，不能切换到另一台 P4`);
    }
    setP4Status(status);
    setP4Revision((value) => value + 1);
    addEvent('device', 'P4 中控已连接', p4Gateway.getBaseUrl());
    setNotice('P4 连接成功，开始读取实时状态');
    return status;
  };

  const forgetP4 = () => {
    p4Gateway.forget();
    setP4Status(makeUnavailableStatus());
    setEnvironmentHistory([]);
    setP4Revision((value) => value + 1);
    setNotice('已忘记该 P4，历史趋势已清空');
  };

  const confirmAction = async () => {
    if (!actionRequest) return;
    if (!canSendPhysicalCommand(p4Status, teacherVerified)) {
      setNotice('现场控制已锁定：请使用当前节点的教师账号验证 PIN，并确认 P4 在线', 'info');
      setActionRequest(null);
      return;
    }
    try {
      const result = await p4Gateway.sendAction(actionRequest.command);
      addEvent('action', actionRequest.title, result.receipt);
      setNotice(result.receipt);
      setActionRequest(null);
      setTimeout(() => setP4Revision((value) => value + 1), 500);
    } catch (error) {
      setNotice(`命令未下发：${error.message}`, 'error');
    }
  };

  const createWebAccount = async (draft) => {
    if (draft.role !== 'teacher' && (!live || !currentNodeId)) throw new Error('请先连接并确认当前 P4 在线，再为该节点创建学生账号');
    const result = await createGatewayAccount(gatewayAccountUrl,
      { ...draft, node_id: currentNodeId, node_label: currentNodeLabel }, user.gatewayToken || '');
    setGatewayAuth({ initialized: true });
    if (result.account.role === 'teacher') await refreshGatewayAccounts(result.token);
    const next = { ...accountToSessionUser(result.account, 'gateway'), gatewayToken: result.token || '' };
    setUser(next);
    setIdentityOpen(false);
    setNotice(result.account.role === 'teacher'
      ? '教师管理员账号已创建：多节点管理已开放，现场控制授权 5 分钟'
      : `学生账号已创建并固定绑定 ${result.account.nodeLabel || currentNodeLabel}`);
    return result.account;
  };

  const loginWebAccount = async (account, pin) => {
    const result = await loginGatewayAccount(gatewayAccountUrl, account, pin, currentNodeId);
    const loggedInAccount = result.account;
    const next = { ...accountToSessionUser(loggedInAccount, 'gateway'), gatewayToken: result.token || '' };
    setUser(next);
    setIdentityOpen(false);
    if (next.role === 'teacher') await refreshGatewayAccounts(next.gatewayToken);
    setNotice(loggedInAccount.role === 'teacher'
      ? '教师 PIN 已验证：现场控制授权 5 分钟；动作仍需逐次确认'
      : '学生账号已登录，实验记录将归入该账号');
    return next;
  };

  const toggleWebAccount = async (accountId, enabled) => {
    if (!teacherAdminAuthenticated) {
      setNotice('请先验证教师 PIN；教师即管理员，可管理多个 P4 节点', 'info');
      return;
    }
    const target = accounts.find((item) => item.id === accountId);
    if (!target) {
      setNotice('没有找到该账号', 'error');
      return;
    }
    if (!enabled && user.id === accountId) {
      setNotice('不能停用当前登录账号', 'error');
      return;
    }
    await setGatewayAccountEnabled(gatewayAccountUrl, accountId, enabled, user.gatewayToken);
    await refreshGatewayAccounts(user.gatewayToken);
    setNotice(enabled ? '账号已启用' : '账号已停用');
  };

  const probePrivateGateway = async (url, quiet = false) => {
    if (!url.trim()) {
      setPrivateGateway((state) => ({ ...state, url: '', status: 'not_configured', latency: null }));
      return;
    }
    let base;
    try { base = normalizeBaseUrl(url); } catch (error) { setPrivateGateway((state) => ({ ...state, url, status: 'offline', latency: null, error: error.message })); return; }
    const started = performance.now();
    const controller = new AbortController();
    const timeout = window.setTimeout(() => controller.abort(), 4500);
    try {
      const response = await fetch(`${base}/health`, { cache: 'no-store', signal: controller.signal });
      if (!response.ok) throw new Error(`HTTP ${response.status}`);
      const payload = await response.json();
      if (!payload || typeof payload !== 'object') throw new Error('网关返回格式不正确');
      setPrivateGateway({
        url: base, status: 'online', latency: Math.round(performance.now() - started),
        model: payload.model || privateGateway.model, services: payload.services,
        localModel: payload.local_model || null,
      });
      if (!quiet) setNotice('局域网智能体网关连接成功');
      return true;
    } catch (error) {
      setPrivateGateway((state) => ({ ...state, url: base, status: 'offline', latency: null, error: error.name === 'AbortError' ? '连接超时，请检查地址和局域网' : error.message }));
      if (!quiet) setNotice('未连接到私有化网关，P4 本地功能仍可运行', 'info');
      return false;
    } finally { window.clearTimeout(timeout); }
  };

  useEffect(() => {
    if (privateGateway.status === 'online') return undefined;
    const target = privateGateway.url || LAN_GATEWAY_URL;
    const autoProbe = async () => {
      const ok = await probePrivateGateway(target, true);
      if (!ok && target === LAN_GATEWAY_URL) await probePrivateGateway(LAN_GATEWAY_IPV4_FALLBACK, true);
    };
    const first = window.setTimeout(autoProbe, privateGateway.status === 'not_configured' ? 400 : 5000);
    const retry = window.setInterval(autoProbe, 30000);
    return () => { window.clearTimeout(first); window.clearInterval(retry); };
  }, [privateGateway.status]);

  const askPrivateAgent = async (question, reportField = '') => {
    if (question === null) { assistantAbortRef.current?.abort(); return; }
    if (!session || !question?.trim()) return;
    if (privateGateway.status !== 'online' || !privateGateway.url) {
      setNotice('请先在“系统连接 → 局域网服务”中连接网关', 'info'); return;
    }
    assistantAbortRef.current?.abort();
    const controller = new AbortController(); assistantAbortRef.current = controller;
    const timeout = setTimeout(() => controller.abort(), 90000);
    const sessionId = session.id;
    const formalRecords = records.filter((item) => item.sessionId === sessionId && !item.example);
    const latest = [...formalRecords].reverse()[0];
    const calculation = calculateExperiment(session, records);
    const body = JSON.stringify({
      question: question.trim(), session_id: sessionId, experiment: session.title,
      current_step: session.steps[session.currentStep] || '',
      latest_measurement: latest ? `${latest.label}：${latest.value}` : '尚无正式记录',
      measurements: formalRecords.slice(-30).map((item) => `${item.time}｜${item.step}｜${item.label}：${item.value}`),
      calculation_summary: calculation?.summary || calculation?.empty || '本实验暂无确定性计算结果',
    });
    let partial = '';
    setAssistantReply({ status: 'loading', question: question.trim(), answer: '', references: [], reportField });
    try {
      let response = await fetch(`${privateGateway.url}/api/v1/voice/stream`, {
        method: 'POST', headers: { 'Content-Type': 'application/json' }, body, signal: controller.signal,
      });
      let payload;
      if (response.status === 404 || response.status === 405) {
        response = await fetch(`${privateGateway.url}/api/v1/agent/answer`, {
          method: 'POST', headers: { 'Content-Type': 'application/json' }, body, signal: controller.signal,
        });
        payload = await response.json().catch(() => ({}));
        if (!response.ok) throw new Error(typeof payload.detail === 'string' ? payload.detail : `HTTP ${response.status}`);
      } else {
        if (!response.ok) throw new Error(`流式接口 HTTP ${response.status}`);
        payload = await readAssistantStream(response, (kind, data, text) => {
          partial = text;
          if (assistantAbortRef.current !== controller || controller.signal.aborted) return;
          if (kind === 'delta' || kind === 'meta') setAssistantReply((previous) => ({ ...previous, status: 'streaming', answer: text, references: data.references || previous.references }));
        });
      }
      if (assistantAbortRef.current !== controller || controller.signal.aborted) return;
      if (typeof payload.answer !== 'string' || !payload.answer.trim()) throw new Error('未收到有效完整回答');
      setAssistantReply({ status: 'ready', question: question.trim(), answer: payload.answer, references: payload.references || [], reportField });
      if (reportField === 'analysis' || reportField === 'conclusion') setReportNotes((items) => ({ ...items, [sessionId]: { ...(items[sessionId] || {}), [reportField]: payload.answer } }));
      addEvent('agent', '小安已结合本次实验记录给出指导', question.trim());
    } catch (error) {
      if (assistantAbortRef.current !== controller) return;
      const explanation = error.name === 'AbortError' ? '回答已停止，当前部分内容未写入报告。' : `回答未完成：${error.message || '网关暂不可用'}。部分内容未写入报告。`;
      setAssistantReply({ status: 'error', question: question.trim(), answer: [explanation, partial || error.partial].filter(Boolean).join('\n\n'), references: [] });
    } finally { clearTimeout(timeout); }
  };

  const askResearchAssistant = async (messages, useWeb, think) => {
    const question = messages?.[messages.length - 1]?.content;
    if (!question?.trim()) return;
    if (role === 'guest' || !user.gatewayToken) {
      setIdentityOpen(true);
      setNotice('登录后可查询本地资料和联网来源', 'info');
      return;
    }
    if (privateGateway.status !== 'online' || !privateGateway.url) {
      setResearchReply({ status: 'error', think: false, messages: [...messages, { role: 'assistant', content: '局域网私有化网关未连接。', engine: '' }], localReferences: [], webSources: [], engine: '' });
      return;
    }
    setResearchReply({ status: 'loading', think: Boolean(think), messages, localReferences: [], webSources: [], engine: '' });
    const formalRecords = accessibleSession ? accessibleRecords.filter((item) => !item.example).slice(-20) : [];
    const context = accessibleSession ? {
      experiment: accessibleSession.title,
      current_step: `第 ${accessibleSession.currentStep + 1}/${accessibleSession.steps.length} 步：${accessibleSession.steps[accessibleSession.currentStep] || ''}`,
      measurements: formalRecords.map((item) => `${item.time}｜${item.step}｜${item.label}：${item.value}`),
      environment: live ? `温度 ${fmt(topStatus.temperature)} °C，湿度 ${fmt(topStatus.humidity)} %，eCO₂ ${fmt(topStatus.co2_ppm, 0)} ppm，烟雾 ${fmt(topStatus.smoke_raw, 0)}，风险 ${percent(topStatus.risk_fused)}` : '',
    } : undefined;
    try {
      const response = await fetch(`${privateGateway.url}/api/v1/ai/chat`, {
        method: 'POST',
        headers: { 'Content-Type': 'application/json', Authorization: `Bearer ${user.gatewayToken}` },
        body: JSON.stringify({ messages, use_web: Boolean(useWeb), think: Boolean(think), context }),
      });
      const payload = await response.json().catch(() => ({}));
      if (!response.ok) throw new Error(payload.detail || `HTTP ${response.status}`);
      setResearchReply({ status: 'ready', think: Boolean(think), messages: [...messages, { role: 'assistant', content: payload.answer || '未收到有效回答', engine: payload.engine || '', think: Boolean(think) }], localReferences: payload.local_references || [], webSources: payload.web_sources || [], engine: payload.engine || '' });
    } catch (error) {
      setResearchReply({ status: 'error', think: Boolean(think), messages: [...messages, { role: 'assistant', content: error.message || '资料查询暂不可用', engine: '' }], localReferences: [], webSources: [], engine: '' });
    }
  };

  const exportWordReport = async () => {
    if (!session) return;
    const formalRecords = records.filter((item) => !item.example);
    const calculation = calculateExperiment(session, records);
    if (privateGateway.status === 'online' && privateGateway.url) {
      try {
        const response = await fetch(`${privateGateway.url}/api/v1/reports`, {
          method: 'POST', headers: { 'Content-Type': 'application/json' },
          body: JSON.stringify({
            session_id: session.id, title: session.title, student_name: session.owner?.name || '', student_account: session.owner?.account || '',
            goal: session.goal, instruments: session.instruments, steps: session.steps, measurements: formalRecords,
            calculation_summary: calculation?.summary || calculation?.empty || '',
            analysis: reportNotes[session.id]?.analysis || '', conclusion: reportNotes[session.id]?.conclusion || '',
          }),
        });
        const payload = await response.json().catch(() => ({}));
        if (!response.ok || !payload.download_url) throw new Error(payload.detail || `HTTP ${response.status}`);
        const link = document.createElement('a');
        link.href = `${privateGateway.url}${payload.download_url}`;
        link.download = `${session.title}_实验报告.docx`;
        document.body.appendChild(link); link.click(); link.remove();
        addEvent('report', '局域网网关已生成 DOCX 实验报告', `${formalRecords.length} 条正式记录`);
        setNotice('已按当前实测数据生成 DOCX 报告');
        return;
      } catch (error) {
        setNotice(`网关报告生成失败，已改用本机 Word 导出：${error.message}`, 'info');
      }
    }
    const tableRows = formalRecords.length ? formalRecords.map((item) => `<tr><td>${escapeHtml(item.time)}</td><td>${escapeHtml(item.step)}</td><td>${escapeHtml(item.label)}</td><td>${escapeHtml(item.value)}</td></tr>`).join('') : '<tr><td colspan="4">尚无正式测量记录</td></tr>';
    const calculationHtml = calculation?.trials ? `<p>${escapeHtml(calculation.summary)}</p><table><tr><th>组次</th><th>摆长</th><th>周期</th><th>g</th></tr>${calculation.trials.map((trial, index) => `<tr><td>${index + 1}</td><td>${trial.lengthCm.toFixed(2)} cm</td><td>${trial.period.toFixed(3)} s</td><td>${trial.g.toFixed(3)} m/s²</td></tr>`).join('')}</table><p>${escapeHtml(calculation.method)}</p>` : `<p>${escapeHtml(calculation?.empty || '本实验没有可自动计算的结果。')}</p>`;
    const html = `<!doctype html><html><head><meta charset="utf-8"><title>${escapeHtml(session.title)}</title><style>body{font-family:"Microsoft YaHei",sans-serif;color:#1f2933;line-height:1.7;margin:32px}h1{font-size:24px}h2{font-size:18px;border-bottom:1px solid #8ea0aa;padding-bottom:5px}table{width:100%;border-collapse:collapse}th,td{border:1px solid #aab7bd;padding:7px;text-align:left}th{background:#edf2f3}</style></head><body><h1>${escapeHtml(session.title)}实验报告</h1><p>学生：${escapeHtml(session.owner?.name || '未填写')}　学号：${escapeHtml(session.owner?.account || '未填写')}　开始时间：${escapeHtml(new Date(session.startedAt).toLocaleString('zh-CN'))}</p><h2>一、实验目的</h2><p>${escapeHtml(session.goal)}</p><h2>二、仪器与材料</h2><p>${escapeHtml(session.instruments.join('、'))}</p><h2>三、实验步骤</h2><ol>${session.steps.map((step) => `<li>${escapeHtml(step)}</li>`).join('')}</ol><h2>四、测量数据</h2><table><tr><th>时间</th><th>步骤</th><th>记录项目</th><th>结果</th></tr>${tableRows}</table><h2>五、自动计算</h2>${calculationHtml}<h2>六、分析与结论</h2><p>${escapeHtml(reportNotes[session.id]?.analysis || '待填写')}</p><p>${escapeHtml(reportNotes[session.id]?.conclusion || '待填写')}</p></body></html>`;
    const blob = new Blob(['\ufeff', html], { type: 'application/msword;charset=utf-8' });
    const url = URL.createObjectURL(blob);
    const link = document.createElement('a');
    link.href = url;
    link.download = `${session.title}_实验报告.doc`;
    link.click();
    URL.revokeObjectURL(url);
    addEvent('report', '实验报告 Word 已导出', `${formalRecords.length} 条正式记录`);
    setNotice('已导出可编辑 Word 实验报告');
  };

  const printReport = () => {
    if (!session) return;
    setActiveView('records');
    setRecordTab('实验报告');
    window.setTimeout(() => window.print(), 180);
  };

  const topStatus = p4Status || makeUnavailableStatus({ state: 'loading', sourceLabel: '正在检查 P4 连接' });
  const selectedNav = activeView === 'experiment-detail' ? 'experiments' : activeView;

  return (
    <div className="app-shell product-shell">
      <a className="skip-link" href="#main-content">跳到主要内容</a>
      <aside className="sidebar">
        <button className="brand" onClick={() => setActiveView('overview')} aria-label="返回总览">
          <span className="brand-dot"><WaveSine size={23} weight="bold" /></span>
          <span><strong>小安实验智护</strong><small>实验安全监管与指导</small></span>
        </button>

        <nav className="main-nav" aria-label="主导航">
          {navItems.map((item) => {
            const Icon = item.icon;
            const active = selectedNav === item.id;
            return <button key={item.id} className={active ? 'active' : ''} aria-current={active ? 'page' : undefined} onClick={() => setActiveView(item.id)}><Icon size={19} weight={active ? 'fill' : 'regular'} /><span>{item.label}</span></button>;
          })}
        </nav>

        <div className="side-system-state">
          <button onClick={() => setConnectionOpen(true)}><span className={`status-dot ${live ? 'online' : 'offline'}`} /><span><strong>{live ? 'P4 已连接' : 'P4 未连接'}</strong><small>{p4BaseUrl || '点击绑定设备'}</small></span><QrCode size={18} /></button>
          <div><span className={`status-dot ${privateGateway.status === 'online' ? 'online' : 'idle'}`} /><span><strong>小安 AI 网关</strong><small>{privateGateway.status === 'online' ? `${privateGateway.latency} ms · 对话与报告` : '本地对话与报告 · 未在线'}</small></span></div>
        </div>

        <button className="profile profile-button" onClick={() => setIdentityOpen(true)}><UserCircle size={36} weight="duotone" /><span><strong>{user.name}</strong><small>{role === 'guest' ? '未登录 · 点击进入' : role === 'teacher' ? (teacherAdminAuthenticated ? '教师管理员 · 多节点管理与现场处置' : '教师账号 · PIN 登录') : `${currentNodeLabel} · 学生会话`}</small></span><CaretRight size={16} /></button>
      </aside>

      <main className="main-area" id="main-content" tabIndex="-1">
        <header className="global-topbar">
          <div className="lab-context"><span className="lab-mark">{live ? currentNodeLabel : 'P4 未连接'}</span><span>电子信息基础实验室</span><i /><span>{topStatus.sourceLabel}</span></div>
          <div className="global-actions">
            <span className={`connection-pill ${topStatus.state || ''}`}><span className="status-dot" />{live ? 'P4 实时联动' : topStatus.stale ? 'P4 连接中断' : 'P4 未连接'}</span>
            {!live && <button className="quiet-button" onClick={() => setConnectionOpen(true)}><QrCode size={18} />连接 P4</button>}
            <button className="solid-small" onClick={() => role === 'guest' ? setIdentityOpen(true) : accessibleSession ? setActiveView('experiment-detail') : setActiveView('experiments')}>{role === 'guest' ? <SignIn size={18} /> : accessibleSession ? <ArrowRight size={18} /> : <BookOpenText size={18} />}{role === 'guest' ? '登录' : accessibleSession ? '继续实验' : '选择实验'}</button>
          </div>
        </header>

        {activeView === 'overview' && <SafetyDashboard status={topStatus} gateway={privateGateway} user={user} session={accessibleSession} onConnect={() => setConnectionOpen(true)} onSafety={() => { setSafetyTab('现场状态'); setActiveView('safety'); }} onVision={() => { setSafetyTab('视觉证据'); setActiveView('safety'); }} onLogin={() => setIdentityOpen(true)} onLearning={() => setActiveView(accessibleSession ? 'experiment-detail' : 'experiments')} />}
        {(activeView === 'experiments' || activeView === 'experiment-detail') && <ExperimentCenter tab={activeView === 'experiment-detail' ? '当前实验' : experimentTab} setTab={(tab) => { setExperimentTab(tab); setActiveView('experiments'); }} session={accessibleSession} status={topStatus} snapshot={snapshot} records={accessibleRecords} instrument={instrument} sampling={sampling} progress={progress} onSample={startSampling} onRecord={recordManualValue} onRecordTrial={recordExperimentTrial} onCompleteStep={completeCurrentStep} onSelectStep={selectExperimentStep} onFinish={finishExperiment} onCreate={() => requestCreateExperiment('blank')} onUseTemplate={requestCreateExperiment} onOpenReport={() => { setRecordTab('实验报告'); setActiveView('records'); }} gateway={privateGateway} assistantReply={assistantReply} onAskAgent={askPrivateAgent} />}
        {activeView === 'research' && <ResearchAssistant gateway={privateGateway} reply={researchReply} signedIn={role !== 'guest' && Boolean(user.gatewayToken)} onLogin={() => setIdentityOpen(true)} onAsk={askResearchAssistant} onClear={() => setResearchReply({ status: 'idle', think: false, messages: [], localReferences: [], webSources: [], engine: '' })} />}
        {activeView === 'safety' && <SafetyAndEvidence tab={safetyTab} setTab={setSafetyTab} status={topStatus} history={environmentHistory}  role={role} verifiedTeacher={teacherVerified} onAction={setActionRequest} onUnlock={() => setIdentityOpen(true)} onConnect={() => setConnectionOpen(true)} baseUrl={p4BaseUrl} />}
        {activeView === 'records' && <RecordsAndReports tab={recordTab} setTab={setRecordTab} session={accessibleSession} records={accessibleRecords} snapshot={snapshot} status={topStatus} events={accessibleEvents} onPrint={printReport} onExportWord={exportWordReport} role={role} notes={accessibleSession ? reportNotes[accessibleSession.id] || {} : {}} onNotes={(next) => accessibleSession && setReportNotes((items) => ({ ...items, [accessibleSession.id]: next }))} />}
        {activeView === 'system' && <SystemCenter tab={systemTab} setTab={setSystemTab} status={topStatus} instrument={instrument} baseUrl={p4BaseUrl} shareUrl={shareUrl} qrDataUrl={qrDataUrl} privateGateway={privateGateway} onProbeGateway={probePrivateGateway} onConnect={() => setConnectionOpen(true)} onForget={forgetP4} onIdentity={() => setIdentityOpen(true)} user={user} accounts={visibleAccounts} teacherAdminAuthenticated={teacherAdminAuthenticated} teacherControlAuthorized={teacherVerified} currentNodeId={currentNodeId} currentNodeLabel={currentNodeLabel} onToggleAccount={toggleWebAccount} />}

        <footer className="status-footer product-footer"><span><Database size={15} />{live ? '现场数据实时' : '现场状态未知'}</span><span>{knowledgeCards.length} 张知识卡可用</span><button onClick={() => setActiveView('system')}>查看系统状态</button></footer>
      </main>

      {newExperimentOpen && <NewExperimentDialog initialTemplateId={typeof newExperimentOpen === 'string' ? newExperimentOpen : 'instrument-wave'} role={role} onClose={() => setNewExperimentOpen(false)} onCreate={createExperiment} />}
      {connectionOpen && <ConnectionDialog initialUrl={p4BaseUrl} shareUrl={shareUrl} qrDataUrl={qrDataUrl} onClose={() => setConnectionOpen(false)} onConnect={connectP4} />}
      {identityOpen && <IdentityDialog user={user} accounts={visibleAccounts} gatewayInitialized={gatewayAuth.initialized} currentNodeId={currentNodeId} currentNodeLabel={currentNodeLabel} onClose={() => setIdentityOpen(false)} onCreateAccount={createWebAccount} onLogin={loginWebAccount} onLogout={() => { setUser(guestUser); setIdentityOpen(false); setNotice('已退出当前 Web 会话', 'info'); }} status={topStatus} />}
      {actionRequest && <ConfirmActionDialog request={actionRequest} onCancel={() => setActionRequest(null)} onConfirm={confirmAction} live={canSendPhysicalCommand(topStatus, teacherVerified)} />}
      {notice.text && <div className={`toast ${notice.tone}`} role="status" aria-live="polite">{notice.tone === 'error' ? <WarningCircle size={18} weight="fill" /> : notice.tone === 'info' ? <Info size={18} weight="fill" /> : <CheckCircle size={18} weight="fill" />}{notice.text}</div>}
    </div>
  );
}

function Overview({ user, session, status, events, assistantContextState, onContinue, onFinish, onChooseExperiment, onLogin, onConnect, onSafety }) {
  const live = status.state === 'live';
  const p4Events = live ? status.briefing?.events?.filter(Boolean) || [] : [];
  const completed = session?.completedSteps?.length || 0;
  const progress = session ? Math.round((completed / session.steps.length) * 100) : 0;
  if (!session) {
    return <section className="page-view overview-page">
      <PageHeading kicker="实验工作台" title="新建一次实验" />
      <section className="getting-started panel">
        <div className="getting-started-copy"><span className="section-kicker">准备就绪</span><h2>选择实验后开始记录</h2><p>{user.role === 'guest' ? '先登录，再选择实验。' : `当前身份：${user.name}`}</p></div>
        <div className="start-actions">
          <button className="secondary" onClick={onLogin}>{user.role === 'guest' ? '登录身份' : '切换身份'}</button>
          <button className="secondary" onClick={onConnect}>{live ? 'P4 已连接' : '连接 P4'}</button>
          <button className="solid-primary" onClick={user.role === 'guest' ? onLogin : onChooseExperiment}>选择实验 <ArrowRight size={17} /></button>
        </div>
      </section>
      <KnowledgeStartGrid onChoose={onChooseExperiment} />
      <SiteSummary status={status} onSafety={onSafety} />
    </section>;
  }
  return <section className="page-view overview-page">
    <PageHeading kicker="实验工作台" title="今天的实验" />
    <section className="current-experiment-hero">
      <div className="hero-copy"><span className="section-kicker">当前实验 · {session.category}</span><h2>{session.title}</h2><div className="hero-meta"><span><Clock size={16} />预计 {session.duration} 分钟</span><span><UsersThree size={16} />{session.owner.name}</span><span><Robot size={16} />小安：{assistantContextState}</span></div><details className="hero-details"><summary>实验目标与知识卡片</summary><p>{session.goal}</p><small>{session.linkedKnowledgeIds.length} 张本地知识卡已关联到本次记录；小安将使用当前步骤和最近一次正式测量辅助回答。</small></details></div>
      <div className="hero-progress"><strong>{progress}%</strong><span>已完成 {completed} / {session.steps.length} 步</span><progress value={progress} max="100" /><button className="solid-primary" onClick={onContinue}>{session.status === 'completed' ? '检查实验与报告' : '继续实验'} <ArrowRight size={18} /></button><button className="secondary" onClick={onFinish}><SignOut size={18} />结束实验</button></div>
    </section>
    <div className="overview-grid">
      <section className="panel next-step-panel"><PanelTitle kicker="下一步" title={session.status === 'completed' ? '检查并生成报告' : '当前实验步骤'} icon={ListChecks} /><div className="next-step-index">{session.currentStep + 1}</div><div><h3>{session.steps[session.currentStep]}</h3><button onClick={onContinue}>进入工作台 <ArrowRight size={16} /></button></div></section>
      <SiteSummary status={status} onSafety={onSafety} compact />
    </div>
    <section className="timeline-ledger panel"><div className="ledger-head"><PanelTitle kicker="过程记录" title="今天记录" icon={Rows} /></div>{[...events.slice(0, 4), ...p4Events.slice(0, 2).map((title, index) => ({ id: `p4-${index}`, time: 'P4', type: 'device', title, detail: '来自当前 P4 摘要接口' }))].map((event) => <div className="ledger-row" key={event.id}><time>{event.time}</time><span className={`event-mark ${event.type}`} /><div><strong>{event.title}</strong></div></div>)}{events.length === 0 && <div className="empty-row">暂无记录。</div>}</section>
  </section>;
}

function SiteSummary({ status, onSafety, compact = false }) {
  const live = status.state === 'live';
  const verdict = safetyVerdict(status);
  const warning = ['danger', 'warning'].includes(verdict.tone);
  return <section className={`panel site-summary ${compact ? '' : 'standalone-summary'}`}><PanelTitle kicker="现场状态" title="实验环境" icon={ShieldCheck} /><div className={`site-conclusion ${warning ? 'warning' : ''} ${live ? '' : 'unknown'}`}><ShieldCheck size={30} weight="duotone" /><div><strong>{verdict.title}</strong><span>{live ? `更新于 ${clockLabel(status.lastUpdated)}` : '未连接，不显示环境结论'}</span></div></div><div className="compact-values"><span>温度 <strong>{live ? `${fmt(status.temperature)} °C` : '—'}</strong></span><span>湿度 <strong>{live ? `${fmt(status.humidity)} %` : '—'}</strong></span><span>风险支持 <strong>{live ? percent(status.risk_fused) : '—'}</strong></span></div><button onClick={onSafety}>{live ? '环境与证据' : '连接 P4'} <ArrowRight size={16} /></button></section>;
}

function KnowledgeStartGrid({ onChoose }) {
  const domains = [['电子', '仪器、信号与电路实验'], ['嵌入式', '开发板上手与串口调试'], ['物理', '测量、误差与基础物理'], ['化学', '过程记录与安全依据']];
  return <section className="knowledge-start"><div><span className="section-kicker">实验库</span><h2>从已有实验开始</h2></div><div>{domains.map(([domain, note]) => <button key={domain} onClick={onChoose}><span>{domain}</span><strong>{note}</strong><small>{knowledgeCards.filter((card) => card.domain === domain).length} 张知识卡</small><ArrowRight size={18} /></button>)}</div></section>;
}

function ExperimentCenter({ tab, setTab, session, status, snapshot, records, instrument, sampling, progress, onSample, onRecord, onRecordTrial, onCompleteStep, onSelectStep, onFinish, onCreate, onUseTemplate, onOpenReport, gateway, assistantReply, onAskAgent }) {
  const tabs = ['当前实验', '实验库', '知识库'];
  const normalized = tabs.includes(tab) ? tab : '当前实验';
  return <section className="page-view">
    <PageHeading kicker="实验中心" title={session ? session.title : '选择实验'} actions={session && <><button className="outline-primary" onClick={() => setTab('实验库')}><BookOpenText size={18} />更换实验</button><button className="secondary" onClick={onFinish}><SignOut size={18} />结束实验</button></>} />
    <SubTabs items={tabs} active={normalized} onChange={setTab} />
    {normalized === '当前实验' && (session ? <ExperimentWorkspace session={session} status={status} snapshot={snapshot} records={records} instrument={instrument} sampling={sampling} progress={progress} onSample={onSample} onRecord={onRecord} onRecordTrial={onRecordTrial} onCompleteStep={onCompleteStep} onSelectStep={onSelectStep} onOpenReport={onOpenReport} gateway={gateway} assistantReply={assistantReply} onAskAgent={onAskAgent} /> : <ExperimentEmpty onChoose={() => setTab('实验库')} />)}
    {normalized === '实验库' && <TemplateLibrary onUse={onUseTemplate} onCreate={onCreate} />}
    {normalized === '知识库' && <KnowledgeLibrary onUseTemplate={onUseTemplate} />}
  </section>;
}

function ExperimentEmpty({ onChoose }) {
  return <section className="panel experiment-empty"><BookOpenText size={48} weight="duotone" /><h2>还没有实验会话</h2><p>选择一个实验开始记录。</p><button className="solid-primary" onClick={onChoose}>进入实验库 <ArrowRight size={18} /></button></section>;
}

const copyText = async (text) => {
  try {
    if (navigator.clipboard && navigator.clipboard.writeText) { await navigator.clipboard.writeText(text); return true; }
  } catch { /* fall through to legacy path for non-secure LAN origins */ }
  try {
    const ta = document.createElement('textarea');
    ta.value = text; ta.setAttribute('readonly', '');
    ta.style.position = 'fixed'; ta.style.opacity = '0';
    document.body.appendChild(ta); ta.select();
    const ok = document.execCommand('copy');
    document.body.removeChild(ta);
    return ok;
  } catch { return false; }
};

const renderInlineMarkdown = (text) => text
  .replace(/\*\*([^*]+)\*\*/g, '<strong>$1</strong>')
  .replace(/`([^`]+)`/g, '<code>$1</code>');

const renderMarkdown = (text) => {
  if (!text) return '';
  const esc = (s) => s.replace(/&/g, '&amp;').replace(/</g, '&lt;').replace(/>/g, '&gt;').replace(/"/g, '&quot;');
  const lines = esc(text).split(/\r?\n/);
  let html = '';
  let listOpen = false;
  const closeList = () => { if (listOpen) { html += '</ul>'; listOpen = false; } };
  for (const raw of lines) {
    const bullet = raw.match(/^\s*[-*•]\s+(.*)$/);
    if (bullet) {
      if (!listOpen) { html += '<ul>'; listOpen = true; }
      html += `<li>${renderInlineMarkdown(bullet[1])}</li>`;
      continue;
    }
    closeList();
    const line = raw.trim();
    if (!line) continue;
    html += `<p>${renderInlineMarkdown(line)}</p>`;
  }
  closeList();
  return html;
};

function ChatMessage({ item }) {
  const [copied, setCopied] = useState(false);
  const copy = async () => { if (await copyText(item.content)) { setCopied(true); setTimeout(() => setCopied(false), 1600); } };
  const label = item.role === 'user' ? '你' : item.engine === 'doubao_thinking' ? '豆包 · 深度思考' : item.engine === 'doubao_api' ? '豆包 API' : item.think ? '本地 Qwen · 思考' : '本地 Qwen';
  return (
    <article className={`research-message ${item.role}`}>
      <span>{label}</span>
      {item.role === 'assistant' && <button type="button" className="copy-button" onClick={copy} aria-label="复制回答">{copied ? <Check size={14} /> : <Copy size={14} />} {copied ? '已复制' : '复制'}</button>}
      {item.role === 'assistant' ? <div className="markdown-body" dangerouslySetInnerHTML={{ __html: renderMarkdown(item.content) }} /> : <p>{item.content}</p>}
    </article>
  );
}

function ResearchAssistant({ gateway, reply, signedIn, onLogin, onAsk, onClear }) {
  const [question, setQuestion] = useState('');
  const [useWeb, setUseWeb] = useState(false);
  const [think, setThink] = useState(false);
  const [messages, setMessages] = useState([]);
  const threadRef = useRef(null);
  const online = gateway?.status === 'online';
  const localReady = gateway?.localModel?.ready;
  const thread = reply.messages?.length ? reply.messages : messages;
  useEffect(() => { threadRef.current?.scrollTo({ top: threadRef.current.scrollHeight, behavior: 'smooth' }); }, [thread.length, reply.status]);
  const submit = (event) => {
    event.preventDefault();
    if (!question.trim() || reply.status === 'loading') return;
    const previousMessages = reply.messages?.length ? reply.messages : messages;
    const nextMessages = [...previousMessages, { role: 'user', content: question.trim() }].slice(-12);
    setMessages(nextMessages);
    setQuestion('');
    onAsk(nextMessages, useWeb, think);
  };
  const handleKeyDown = (event) => {
    if (event.key !== 'Enter' || event.shiftKey) return;
    event.preventDefault();
    if (!question.trim() || reply.status === 'loading') return;
    const previousMessages = reply.messages?.length ? reply.messages : messages;
    const nextMessages = [...previousMessages, { role: 'user', content: question.trim() }].slice(-12);
    setMessages(nextMessages);
    setQuestion('');
    onAsk(nextMessages, useWeb, think);
  };
  const presets = ['帮我规划一阶 RC 电路截止频率的演示流程', '今天适合做哪些大学电子实验？', '帮我把实验现象整理成汇报稿'];
  const clearConversation = () => { setMessages([]); setQuestion(''); onClear(); };
  return <section className="page-view research-page"><PageHeading kicker="AI CHAT" title="小安 AI 对话" actions={thread.length > 0 && <button className="quiet-button" onClick={clearConversation}><ArrowClockwise size={17} />新对话</button>} />
    <div className="research-workspace"><aside className="research-sidebar"><section className="panel research-profile"><div className="research-agent-mark"><Robot size={25} weight="duotone" /></div><div><strong>小安 AI</strong><span>对话、指导、资料查询</span></div></section><section className="panel research-status"><span>模型</span><strong>{useWeb ? (think ? '豆包 · 深度思考' : '豆包 API') : think ? '本地 Qwen · 思考' : localReady ? '本地 Qwen' : gateway?.services?.doubao_fallback ? '豆包兜底' : '本地模型'}</strong><small>{gateway?.services?.web_research ? '联网查询可用' : '本地对话优先'}</small></section><section className="panel research-suggestions"><span className="section-kicker">快捷输入</span>{presets.map((item) => <button key={item} type="button" onClick={() => setQuestion(item)}>{item}</button>)}</section></aside>
      <section className="panel research-chat" aria-live="polite"><header className="research-chat-head"><div><strong>新对话</strong><span>{online ? '已连接网关' : '网关未连接'}</span></div><span className={`research-live ${online ? 'online' : ''}`}><i />{online ? '在线' : '离线'}</span></header><div className="research-thread" ref={threadRef}>{thread.length === 0 ? <div className="research-empty"><Robot size={38} weight="duotone" /><strong>直接问小安</strong><span>可以问实验，也可以问学习、汇报、排查和资料。</span></div> : thread.map((item, index) => <ChatMessage key={`${item.role}-${index}-${item.content.slice(0, 20)}`} item={item} />)}{reply.status === 'loading' && <div className="research-loading"><Activity className="spin" size={18} />{useWeb && think ? '豆包深度思考中' : think ? '本地深度思考中' : '正在回答'}</div>}</div>{reply.localReferences?.length > 0 && !useWeb && <div className="reference-group"><strong>本地知识卡片</strong>{reply.localReferences.map((item) => <span key={item.id}><BookBookmark size={15} />{item.topic}</span>)}</div>}{reply.webSources?.length > 0 && <div className="reference-group web-sources"><strong>联网来源</strong>{reply.webSources.map((item) => <a key={item.url} href={item.url} target="_blank" rel="noreferrer"><LinkSimple size={15} />{item.title}</a>)}</div>}{!signedIn ? <div className="research-signin"><span>登录后开始对话。</span><button className="solid-primary" onClick={onLogin}><SignIn size={18} />登录</button></div> : <form className="research-composer" onSubmit={submit}><textarea value={question} onChange={(event) => setQuestion(event.target.value)} onKeyDown={handleKeyDown} placeholder="输入问题，Enter 发送，Shift + Enter 换行" rows="2" /><div><div className="research-toggles"><label className="research-mode"><input type="checkbox" checked={useWeb} onChange={(event) => setUseWeb(event.target.checked)} disabled={!online || !gateway?.services?.doubao_fallback} /><span>联网</span></label><label className="research-mode"><input type="checkbox" checked={think} onChange={(event) => setThink(event.target.checked)} disabled={!online} /><span>思考</span></label></div><button className="solid-primary" type="submit" disabled={!online || !question.trim() || reply.status === 'loading'}>{reply.status === 'loading' ? <Activity className="spin" size={18} /> : <ArrowRight size={18} />}发送</button></div></form>}</section></div>
  </section>;
}

function ExperimentWorkspace({ session, status, snapshot, records, instrument, sampling, progress, onSample, onRecord, onRecordTrial, onCompleteStep, onSelectStep, onOpenReport, gateway, assistantReply, onAskAgent }) {
  const currentStep = session.steps[session.currentStep];
  // A disconnected adapter must never create charts or "measurements". Legacy
  // SCPI sessions fall back to the same manual, traceable record form.
  const hasScope = session.dataSources.includes('scpi') && instrument.kind !== 'mock';
  const live = status.state === 'live';
  const completed = new Set(session.completedSteps || []);
  const sampleLabel = '开始 5 秒采样';
  return <div className="experiment-workspace">
    <section className="step-banner"><div><span className="section-kicker">当前步骤 · {session.currentStep + 1}/{session.steps.length}</span><h2>{currentStep}</h2><details className="step-goal"><summary>查看实验目标</summary><p>{session.goal}</p></details></div><div className="step-actions"><button className="secondary" onClick={() => onSelectStep(session.currentStep - 1)} disabled={session.currentStep === 0}><ArrowLeft size={18} />上一步</button>{hasScope && <button className="solid-primary" onClick={onSample} disabled={sampling}>{sampling ? <Activity className="spin" size={18} /> : <Play size={18} weight="fill" />}{sampling ? `采样中 ${progress}%` : sampleLabel}</button>}<button className="secondary" onClick={onCompleteStep}><Check size={18} />{session.currentStep === session.steps.length - 1 ? '完成实验' : '完成并下一步'}</button><button className="secondary" onClick={() => onSelectStep(session.currentStep + 1)} disabled={session.currentStep === session.steps.length - 1}>下一步 <ArrowRight size={18} /></button></div></section>
    <div className="workspace-grid">
      <section className="timeline-panel panel"><div className="panel-title"><div><span className="section-kicker">实验流程</span><h3>可随时回看和补录</h3></div><span className="count">完成 {completed.size} / {session.steps.length}</span></div><div className="timeline">{session.steps.map((step, index) => { const state = completed.has(index) ? 'done' : index === session.currentStep ? 'active' : 'todo'; return <button type="button" className={`timeline-item ${state}`} key={`${index}-${step}`} onClick={() => onSelectStep(index)} aria-current={index === session.currentStep ? 'step' : undefined}><div className="timeline-marker">{state === 'done' ? <Check size={14} /> : index + 1}</div><div className="timeline-content"><div><strong>{step}</strong></div><p>{state === 'active' ? '当前正在记录；切换步骤不会丢失已有数据。' : state === 'done' ? '已完成，可返回补录或检查。' : '尚未完成，点击可提前查看。'}</p>{state === 'active' && <span className="now-chip">当前步骤</span>}</div></button>; })}</div></section>
      <section className="measurement-panel panel">{hasScope ? <ScopeMeasurement snapshot={snapshot} instrument={instrument} /> : <ManualMeasurement session={session} records={records} onRecord={onRecord} onRecordTrial={onRecordTrial} status={status} />}</section>
      <aside className="right-rail">
        <section className="panel compact-safety"><PanelTitle kicker="现场状态" title="实验环境" icon={ShieldCheck} /><div className={`safety-status ${live ? '' : 'unknown'}`}><CheckCircle size={22} weight="fill" /><span><strong>{!live ? '等待 P4 数据' : status.risk_fused > .45 ? '建议复核' : '当前未见明显异常'}</strong><small>{status.sourceLabel}</small></span></div><div className="safety-rows"><div><Thermometer size={17} /><span>温度</span><strong>{live ? `${fmt(status.temperature)} °C` : '—'}</strong></div><div><Drop size={17} /><span>湿度</span><strong>{live ? `${fmt(status.humidity)} %` : '—'}</strong></div><div><Gauge size={17} /><span>空气质量</span><strong>{!live ? '未判断' : status.gas_alarm ? '异常' : '未见告警'}</strong></div></div></section>
        <ExperimentAssistant session={session} gateway={gateway} reply={assistantReply} onAsk={onAskAgent} />
        <section className="panel record-card"><PanelTitle kicker="过程归档" title="本次实验" icon={Database} /><div><WaveSine size={18} /><span>正式测量</span><strong>{records.filter((item) => !item.example).length} 项</strong></div><div><BookOpenText size={18} /><span>知识卡片</span><strong>{session.linkedKnowledgeIds.length} 项</strong></div><button onClick={onOpenReport}><FileText size={18} /><span>报告草稿</span><strong>检查</strong><ArrowRight size={15} /></button></section>
      </aside>
    </div>
  </div>;
}

function ExperimentAssistant({ session, gateway, reply, onAsk }) {
  const [question, setQuestion] = useState('');
  const online = gateway?.status === 'online';
  const generating = ['loading', 'streaming'].includes(reply?.status);
  const submit = (event) => {
    event.preventDefault();
    if (!question.trim() || generating) return;
    onAsk(question); setQuestion('');
  };
  const draftAnalysis = () => onAsk('请只依据本次真实记录和确定性计算结果，整理为实验报告的“现象与分析”段。缺少的现象或数据要明确指出，不要补写。', 'analysis');
  const draftConclusion = () => onAsk('请只依据本次真实记录和确定性计算结果，整理为实验报告的“实验结论”段。结论要说明数据是否支持实验目的；缺少关键数据时只能说明无法下结论。', 'conclusion');
  return <section className="panel assistant-card">
    <PanelTitle kicker="小安 · 实验协作" title={online ? '结合本次记录提问' : '本步骤依据'} icon={Sparkle} />
    <div className="knowledge-citations">{session.linkedKnowledgeIds.map((id) => { const card = findKnowledgeCard(id); return card && <span key={id}><BookBookmark size={14} />{card.title}</span>; })}</div>
    {online ? <form className="assistant-ask" onSubmit={submit}>
      <label>例如：这组数据的误差可能来自哪里？<textarea value={question} onChange={(event) => setQuestion(event.target.value)} placeholder="小安会读取当前实验、步骤和最近一条实测记录" rows="3" /></label>
      <button className="outline-primary" type="submit" disabled={!question.trim() || generating}>{generating ? '正在整理…' : '请小安分析'}</button>
    </form> : <details className="assistant-context" open><summary>为什么暂时不能直接问答？</summary><p>连接局域网私有网关后，小安才会将本步骤与实测记录一起交给本地模型；未连接时只展示离线知识卡片，不伪造 AI 回答。</p></details>}
    {online && <div className="assistant-draft-actions"><button type="button" onClick={draftAnalysis} disabled={generating}>整理现象与分析</button><button type="button" onClick={draftConclusion} disabled={generating}>生成审慎结论</button></div>}
    {['ready', 'streaming'].includes(reply?.status) && <div className="assistant-answer"><strong>{reply.status === 'streaming' ? '正在逐段生成 · 尚未写入报告' : reply.reportField === 'analysis' ? '已写入报告草稿：现象与分析' : reply.reportField === 'conclusion' ? '已写入报告草稿：实验结论' : '小安的建议'}</strong><p>{reply.answer}</p>{reply.references?.length > 0 && <small>依据：{reply.references.map((item) => item.topic).join('；')}</small>}</div>}
    {generating && <button className="secondary" type="button" onClick={() => onAsk(null)}>停止本次回答</button>}
    {reply?.status === 'error' && <div className="assistant-answer error"><strong>回答已停止或未完成</strong><p>{reply.answer}</p></div>}
  </section>;
}

function ScopeMeasurement({ snapshot, instrument }) {
  const m = snapshot.metrics;
  const example = instrument.kind === 'mock';
  if (example) return <section className="instrument-empty" role="status"><ChartLine size={34} /><h3>尚未接入真实示波器</h3><p>当前实验只支持手工录入真实读数；不会显示模拟波形、模拟幅频曲线，也不会生成任何仪器结论。</p></section>;
  return <><div className="measurement-head"><div><span className="section-kicker">示波器数据</span><h3>双通道波形与频响</h3></div><span className={`instrument-badge ${example ? 'example' : ''}`}><i />{example ? '示例数据源' : instrument.transport}</span></div>{example && <div className="sample-warning"><Info size={18} /><span><strong>当前未连接真实示波器。</strong>以下曲线用于展示界面和报告结构，不会计入正式实验结果。</span></div>}<div className="chart-stack"><div className="chart-card dark-chart"><div className="chart-card-head"><div><strong>{example ? '示例时域波形' : '时域波形'}</strong><span>CH1 输入 · CH2 输出</span></div><span>时基 500 μs/div</span></div><div className="chart-frame"><ResponsiveContainer width="100%" height="100%"><LineChart data={snapshot.waveform} margin={{ top: 8, right: 12, left: -10, bottom: 0 }}><CartesianGrid stroke="rgba(196,219,223,.11)" strokeDasharray="2 3" /><XAxis dataKey="time" type="number" domain={[0, 4]} tickCount={9} stroke="#71868c" tick={{ fill: '#9eb0b4', fontSize: 11 }} unit=" ms" /><YAxis domain={[-1.2, 1.2]} stroke="#71868c" tick={{ fill: '#9eb0b4', fontSize: 11 }} unit=" V" /><Tooltip content={<ChartTooltip unit="V" />} /><Legend verticalAlign="top" align="right" iconType="line" wrapperStyle={{ fontSize: 11, top: -4 }} /><Line name="CH1 输入" type="monotone" dataKey="input" stroke="#e4bd67" strokeWidth={1.7} dot={false} isAnimationActive={false} /><Line name="CH2 输出" type="monotone" dataKey="output" stroke="#64c6ca" strokeWidth={1.8} dot={false} isAnimationActive={false} /></LineChart></ResponsiveContainer></div></div><div className="chart-card dark-chart response-chart"><div className="chart-card-head"><div><strong>{example ? '示例幅频响应' : '幅频响应'}</strong><span>扫频 80 Hz — 20 kHz</span></div><span>−3 dB 截止点</span></div><div className="chart-frame"><ResponsiveContainer width="100%" height="100%"><LineChart data={snapshot.response} margin={{ top: 8, right: 14, left: -5, bottom: 0 }}><CartesianGrid stroke="rgba(196,219,223,.11)" strokeDasharray="2 3" /><XAxis dataKey="frequency" type="number" scale="log" domain={[80, 20000]} ticks={[100, 300, 1000, 3000, 10000, 20000]} stroke="#71868c" tick={{ fill: '#9eb0b4', fontSize: 11 }} tickFormatter={(value) => value >= 1000 ? `${value / 1000}k` : value} /><YAxis domain={[-24, 1]} ticks={[-24, -18, -12, -6, -3, 0]} stroke="#71868c" tick={{ fill: '#9eb0b4', fontSize: 11 }} unit=" dB" /><Tooltip content={<ChartTooltip unit="dB" />} labelFormatter={(value) => `${value} Hz`} /><ReferenceLine x={Math.round(m.measuredCutoff)} stroke="#e4bd67" strokeDasharray="5 4" /><ReferenceLine y={-3} stroke="#9d6b56" strokeDasharray="4 4" /><Line name="理论" type="monotone" dataKey="theoretical" stroke="#7f9297" strokeWidth={1.2} strokeDasharray="5 4" dot={false} isAnimationActive={false} /><Line name={example ? '示例' : '实测'} type="monotone" dataKey="measured" stroke="#64c6ca" strokeWidth={2} dot={false} isAnimationActive={false} /></LineChart></ResponsiveContainer></div></div></div><div className="metric-strip"><div><span>理论截止频率</span><strong>{fmt(m.theoreticalCutoff / 1000, 2)} kHz</strong></div><div><span>{example ? '示例截止频率' : '实测截止频率'}</span><strong>{fmt(m.measuredCutoff / 1000, 2)} kHz</strong></div><div><span>{example ? '示例误差' : '截止频率误差'}</span><strong className="positive">+{fmt(m.cutoffError)}%</strong></div><div><span>1 kHz 相位差</span><strong>{fmt(m.phase)}°</strong></div></div><div className="explanation"><Sparkle size={18} weight="fill" /><p><strong>{example ? '示例分析：' : '小安分析：'}</strong>1 kHz 位于截止频率以下，增益 {fmt(m.gainDb, 2)} dB、相位滞后 {Math.abs(m.phase).toFixed(1)}°。接入真实 SCPI 网关后，系统再把仪器采样写入正式报告。</p></div></>;
}

function ManualMeasurement({ session, records, onRecord, onRecordTrial, status }) {
  const [field, setField] = useState(session.dataFields[0] || '观察现象');
  const [value, setValue] = useState('');
  const [trial, setTrial] = useState(() => Object.fromEntries((session.recordSchema || []).map((item) => [item.id, item.defaultValue ?? ''])));
  useEffect(() => {
    setField(session.dataFields[0] || '观察现象'); setValue('');
    setTrial(Object.fromEntries((session.recordSchema || []).map((item) => [item.id, item.defaultValue ?? ''])));
  }, [session.id]);
  const live = status.state === 'live';
  const structured = Array.isArray(session.recordSchema) && session.recordSchema.length > 0;
  const calculation = calculateExperiment(session, records);
  const saveTrial = () => {
    const incomplete = session.recordSchema.some((item) => item.required && String(trial[item.id] ?? '').trim() === '');
    if (incomplete) return;
    onRecordTrial(trial);
    setTrial(Object.fromEntries(session.recordSchema.map((item) => [item.id, item.defaultValue ?? ''])));
  };
  return <><div className="measurement-head"><div><span className="section-kicker">实验记录</span><h3>{structured ? '录入一组单摆数据' : '本步骤数据记录'}</h3></div><span className="instrument-badge"><i />实验会话</span></div><div className="manual-capture"><div className="capture-form">{structured ? <>{session.recordSchema.map((item) => <label key={item.id}>{item.label}{item.unit ? `（${item.unit}）` : ''}<input type={item.type === 'number' ? 'number' : 'text'} min={item.min} step={item.type === 'number' ? 'any' : undefined} value={trial[item.id] ?? ''} onChange={(event) => setTrial({ ...trial, [item.id]: event.target.value })} placeholder={item.hint} /></label>)}<button className="solid-primary" onClick={saveTrial} disabled={session.recordSchema.some((item) => item.required && String(trial[item.id] ?? '').trim() === '')}><Plus size={18} />保存这一组数据</button></> : <><label>记录项目<select value={field} onChange={(event) => setField(event.target.value)}>{session.dataFields.map((item) => <option key={item}>{item}</option>)}</select></label><label>实测值或观察<input value={value} onChange={(event) => setValue(event.target.value)} placeholder="例如：3.28 V，或观察到的现象" /></label><button className="solid-primary" onClick={() => { onRecord(field, value); setValue(''); }} disabled={!value.trim()}><Plus size={18} />保存本步骤记录</button></>}</div><div className={`p4-snapshot-strip ${live ? '' : 'unavailable'}`}>{live ? <><span><Thermometer size={18} />温度 <strong>{fmt(status.temperature)} °C</strong></span><span><Drop size={18} />湿度 <strong>{fmt(status.humidity)} %</strong></span><span><Wind size={18} />eCO₂ <strong>{fmt(status.co2_ppm, 0)} ppm</strong></span><span><Gauge size={18} />烟雾 <strong>{fmt(status.smoke_raw, 0)}</strong></span></> : <span className="snapshot-unavailable"><Info size={18} /><strong>现场快照未采集</strong>连接并启动 P4 后才会记录环境数据与基线。</span>}</div></div>{calculation && <CalculationPanel calculation={calculation} />}<div className="compact-table"><div className="table-head"><span>时间</span><span>步骤</span><span>记录项目</span><span>值</span><span>来源</span></div>{records.slice(-7).reverse().map((item) => <div className="table-row" key={item.id}><span>{item.time}</span><span>{item.step}</span><strong>{item.label}</strong><span>{item.value}</span><span>{item.source}</span></div>)}{records.length === 0 && <div className="empty-row">还没有记录。选择一个项目，填入读数或观察结果。</div>}</div></>;
}

function CalculationPanel({ calculation }) {
  return <section className="calculation-panel" aria-live="polite"><div><span className="section-kicker">自动计算</span><h4>{calculation.title}</h4></div>{calculation.empty ? <p>{calculation.empty}</p> : <><p>{calculation.summary}</p><div className="calculation-metrics"><span>平均周期<strong>{calculation.meanPeriod.toFixed(3)} s</strong></span><span>计算 g<strong>{calculation.meanG.toFixed(3)} m/s²</strong></span><span>相对偏差<strong>{calculation.relativeError.toFixed(2)}%</strong></span></div><small>{calculation.method}</small></>}</section>;
}

function TemplateLibrary({ onUse, onCreate }) {
  const [query, setQuery] = useState('');
  const [domain, setDomain] = useState('全部');
  const templates = experimentTemplates.filter((item) => item.id !== 'blank');
  const domains = ['全部', ...new Set(templates.map((item) => item.category))];
  const filtered = templates.filter((template) => {
    const cards = template.linkedKnowledgeIds.map(findKnowledgeCard).filter(Boolean);
    const haystack = `${template.title}${template.goal}${template.instruments.join('')}${cards.map((card) => `${card.title}${card.aliases.join('')}`).join('')}`.toLowerCase();
    return (domain === '全部' || template.category === domain) && haystack.includes(query.trim().toLowerCase());
  });
  return <div className="experiment-library"><section className="library-toolbar panel"><div><span className="section-kicker">实验库</span><h2>从已审核的知识卡建立实验</h2><p>选择后自动带入实验目的、仪器、步骤和记录项目，开始前仍可调整。</p></div><div className="library-controls"><label><MagnifyingGlass size={18} /><input value={query} onChange={(event) => setQuery(event.target.value)} placeholder="搜索实验、仪器或知识点" /></label><div className="filter-line">{domains.map((item) => <button key={item} className={domain === item ? 'active' : ''} onClick={() => setDomain(item)}>{item}</button>)}</div></div></section><div className="experiment-card-grid">{filtered.map((template) => { const cards = template.linkedKnowledgeIds.map(findKnowledgeCard).filter(Boolean); return <article className="experiment-card panel" key={template.id}><header><span className="domain-tag">{template.category}</span><span>{template.duration} 分钟 · {template.steps.length} 步</span></header><h3>{template.title}</h3><p>{template.goal}</p><dl><div><dt>建议仪器</dt><dd>{template.instruments.slice(0, 3).join('、')}</dd></div><div><dt>关联卡片</dt><dd>{cards.length ? cards.map((card) => card.title).slice(0, 2).join('、') : '待补充'}</dd></div></dl><button className="solid-primary" onClick={() => onUse(template.id)}>开始此实验 <ArrowRight size={16} /></button></article>; })}{filtered.length === 0 && <div className="empty-library panel"><MagnifyingGlass size={34} /><strong>没有找到匹配实验</strong><span>换一个关键词，或创建自己的实验流程。</span></div>}</div><section className="custom-experiment-link panel"><div><NotePencil size={26} /><span><strong>没有合适模板？</strong><small>可基于知识库创建自己的实验，系统仍会保留步骤、数据和报告结构。</small></span></div><button className="outline-primary" onClick={onCreate}><Plus size={17} />自定义实验</button></section></div>;
}

function CustomExperimentIntro({ onCreate }) {
  return <section className="custom-intro panel"><div><span className="section-kicker">NO-CODE SESSION</span><h2>定义你自己的实验过程</h2><p>不是让 AI 凭空生成一份说明书，而是由你明确实验目的、步骤、数据字段和报告结构；小安在这个边界内提供指导和记录。</p><ol><li><strong>基本信息</strong><span>学科、名称、目的、预计时长</span></li><li><strong>实验步骤</strong><span>操作顺序、完成条件和风险提醒</span></li><li><strong>数据来源</strong><span>手动记录、P4 环境、示波器或 MaixCAM Pro 证据</span></li><li><strong>知识与报告</strong><span>选择依据卡片和最终报告章节</span></li></ol><button className="solid-primary" onClick={onCreate}><Plus size={18} />开始定义实验</button></div><div className="custom-boundary"><Info size={26} /><h3>产品边界</h3><p>学生可创建个人实验；教师可审核后发布为班级模板。知识卡会作为回答依据，但不会替代实验指导书、仪器手册或化学品 SDS。</p></div></section>;
}

function KnowledgeLibrary({ onUseTemplate }) {
  const [query, setQuery] = useState('');
  const [domain, setDomain] = useState('全部');
  const [selectedId, setSelectedId] = useState(knowledgeCards[0].id);
  const filtered = knowledgeCards.filter((card) => (domain === '全部' || card.domain === domain) && `${card.title}${card.summary}${card.aliases.join('')}`.toLowerCase().includes(query.toLowerCase()));
  const selected = findKnowledgeCard(selectedId) || filtered[0];
  const relatedTemplate = experimentTemplates.find((item) => item.linkedKnowledgeIds.includes(selected?.id));
  return <div className="knowledge-layout"><section className="knowledge-index panel"><div className="search-line"><MagnifyingGlass size={18} /><input value={query} onChange={(event) => setQuery(event.target.value)} placeholder="搜索实验、仪器或故障现象" /></div><div className="filter-line">{['全部', '电子', '嵌入式', '物理', '化学'].map((item) => <button key={item} className={domain === item ? 'active' : ''} onClick={() => setDomain(item)}>{item}</button>)}</div><div className="knowledge-rows">{filtered.map((card) => <button key={card.id} className={selected?.id === card.id ? 'active' : ''} onClick={() => setSelectedId(card.id)}><span className="domain-tag">{card.domain}</span><span><strong>{card.title}</strong><small>{card.summary}</small></span><CaretRight size={16} /></button>)}</div></section>{selected && <section className="knowledge-detail panel"><div className="knowledge-title"><div><span className="section-kicker">KNOWLEDGE CARD · {selected.version}</span><h2>{selected.title}</h2></div><span className={`offline-chip ${selected.offline ? '' : 'draft'}`}><Database size={15} />{selected.offline ? '离线可用' : '教师草稿'}</span></div><p className="knowledge-summary">{selected.detail}</p><dl><div><dt>存储位置</dt><dd>{selected.origin}</dd></div><div><dt>检索别名</dt><dd>{selected.aliases.join('、')}</dd></div><div><dt>引用来源</dt><dd>{selected.sources.join('；')}</dd></div></dl><div className="knowledge-note"><ShieldCheck size={20} /><p>智能体回答可展开此卡片附带的来源；当前 P4 词法检索尚未把 sources 字段注入回答，局域网 RAG 接入后再显示“本轮已引用”。</p></div>{relatedTemplate && <button className="solid-primary" onClick={() => onUseTemplate(relatedTemplate.id)}><Flask size={18} />以此创建“{relatedTemplate.title}”</button>}</section>}</div>;
}

function SafetyAndEvidence({ tab, setTab, status, history, role, verifiedTeacher, onAction, onUnlock, onConnect, baseUrl }) {
  const tabs = role === 'teacher' ? ['现场状态', '风险判定', '视觉证据', '处置记录'] : ['现场状态', '风险判定', '视觉证据'];
  return <section className="page-view"><PageHeading kicker="安全底座" title="安全与证据" /><SubTabs items={tabs} active={tab} onChange={setTab} />{tab === '现场状态' && <EnvironmentPanel status={status} history={history} />}{tab === '风险判定' && <FusionPanel status={status} />}{tab === '视觉证据' && <><MaixLiveVideo /><VisionEvidence status={status} /></>}{tab === '处置记录' && <ResponsePanel status={status} role={role} canActuate={canSendPhysicalCommand(status, verifiedTeacher)} onAction={onAction} onUnlock={onUnlock} onConnect={onConnect} baseUrl={baseUrl} />}</section>;
}

function EnvironmentPanel({ status, history }) {
  const [metric, setMetric] = useState('temperature');
  const defs = {
    temperature: { label: '温度', unit: '°C', baseline: status.baseline?.temp?.mean, minSpan: 4, minStep: 1, digits: 1 },
    humidity: { label: '湿度', unit: '%', baseline: status.baseline?.humidity?.mean, minSpan: 20, minStep: 5, digits: 1 },
    co2: { label: 'eCO₂', unit: 'ppm', baseline: status.baseline?.co2?.mean, minSpan: 200, minStep: 50, digits: 0 },
    smoke: { label: '烟雾原始值', unit: '', baseline: status.baseline?.smoke?.mean, minSpan: 200, minStep: 50, digits: 0 },
    tvoc: { label: 'TVOC', unit: 'ppb', baseline: status.baseline?.tvoc?.mean, minSpan: 200, minStep: 50, digits: 0 },
  };
  const def = defs[metric];
  const live = status.state === 'live';
  const recentHistory = history.filter((item) => !item.timestamp || item.timestamp >= Date.now() - 5 * 60 * 1000);
  const currentValues = recentHistory.map((item) => item[metric]).filter(hasNumericValue).map(Number);
  const currentValue = currentValues.length ? currentValues[currentValues.length - 1] : null;
  const scaleValues = Number.isFinite(def.baseline) ? [...currentValues, Number(def.baseline)] : currentValues;
  const observedMin = scaleValues.length ? Math.min(...scaleValues) : 0;
  const observedMax = scaleValues.length ? Math.max(...scaleValues) : def.minSpan;
  const scaleSpan = Math.max(observedMax - observedMin, def.minSpan);
  const scaleCenter = (observedMin + observedMax) / 2;
  const nonNegativeMetric = metric !== 'temperature';
  const rawLower = nonNegativeMetric ? Math.max(0, scaleCenter - scaleSpan * .6) : scaleCenter - scaleSpan * .6;
  const rawUpper = scaleCenter + scaleSpan * .6;
  const roughStep = Math.max(def.minStep, (rawUpper - rawLower) / 4);
  const magnitude = 10 ** Math.floor(Math.log10(roughStep || 1));
  const normalizedStep = roughStep / magnitude;
  const stepFactor = normalizedStep <= 1 ? 1 : normalizedStep <= 2 ? 2 : normalizedStep <= 2.5 ? 2.5 : normalizedStep <= 5 ? 5 : 10;
  const tickStep = stepFactor * magnitude;
  const domainLower = nonNegativeMetric ? Math.max(0, Math.floor(rawLower / tickStep) * tickStep) : Math.floor(rawLower / tickStep) * tickStep;
  const domainUpper = Math.max(domainLower + tickStep * 4, Math.ceil(rawUpper / tickStep) * tickStep);
  const tickCount = Math.round((domainUpper - domainLower) / tickStep);
  const yTicks = Array.from({ length: tickCount + 1 }, (_, index) => Number((domainLower + index * tickStep).toFixed(6)));
  const baselineOffset = Number.isFinite(def.baseline) && Number.isFinite(currentValue) ? currentValue - def.baseline : null;
  const displayValue = (value) => Number.isFinite(value) ? `${Number(value).toFixed(def.digits)}${def.unit ? ` ${def.unit}` : ''}` : '—';
  const rows = [
    ['温度', live ? `${fmt(status.temperature)} °C` : '—', status.baseline?.temp?.z, 'S3 → P4'],
    ['湿度', live ? `${fmt(status.humidity)} %` : '—', status.baseline?.humidity?.z, 'S3 → P4'],
    ['eCO₂', live ? `${fmt(status.co2_ppm, 0)} ppm` : '—', status.baseline?.co2?.z, 'S3 → P4'],
    ['TVOC', live ? `${fmt(status.tvoc_ppb, 0)} ppb` : '—', status.baseline?.tvoc?.z, 'S3 → P4'],
    ['烟雾', live ? fmt(status.smoke_raw, 0) : '—', status.baseline?.smoke?.z, 'S3 → P4'],
  ];
  if (!live) return <section className="panel unavailable-panel"><CloudSlash size={44} weight="duotone" /><h2>尚未收到小安现场数据</h2><p>当前没有启动或连接 P4，因此环境读数、趋势和基线均不可用。页面不会自行生成数值。</p><div className="unknown-facts"><span>环境数据<strong>未采集</strong></span><span>自适应基线<strong>未开始</strong></span><span>风险判断<strong>无法形成</strong></span></div></section>;
  return <div className="safety-analysis-layout"><section className="panel trend-panel"><div className="trend-head"><PanelTitle kicker="环境趋势" title={`${def.label}：实时值与基线`} icon={ChartLine} /><div className="segmented">{Object.entries(defs).map(([key, item]) => <button key={key} className={metric === key ? 'active' : ''} onClick={() => setMetric(key)}>{item.label}</button>)}</div></div><div className="trend-summary"><span>最新值<strong>{displayValue(currentValue)}</strong></span><span>当前基线<strong>{displayValue(def.baseline)}</strong></span><span>相对偏移<strong className={Number.isFinite(baselineOffset) && Math.abs(baselineOffset) > tickStep ? 'warning' : ''}>{Number.isFinite(baselineOffset) ? `${baselineOffset >= 0 ? '+' : ''}${displayValue(baselineOffset)}` : '暂未提供'}</strong></span></div>{recentHistory.length ? <div className="environment-chart"><ResponsiveContainer width="100%" height="100%"><LineChart data={recentHistory} margin={{ top: 18, right: 22, left: 8, bottom: 4 }}><CartesianGrid stroke="#d7ddd9" strokeDasharray="4 4" vertical={false} /><XAxis dataKey="time" tick={{ fontSize: 13, fill: '#68736f' }} tickMargin={10} minTickGap={34} stroke="#a1aaa7" /><YAxis domain={[domainLower, domainUpper]} ticks={yTicks} tick={{ fontSize: 13, fill: '#68736f' }} tickMargin={8} width={def.unit === 'ppm' ? 78 : 64} stroke="#a1aaa7" unit={def.unit ? ` ${def.unit}` : ''} /><Tooltip formatter={(value) => [displayValue(Number(value)), def.label]} labelFormatter={(label) => `采样时间 ${label}`} /><Line type="monotone" dataKey={metric} name={def.label} stroke="#2b7889" strokeWidth={2.6} dot={false} activeDot={{ r: 4 }} connectNulls={false} isAnimationActive={false} />{Number.isFinite(def.baseline) && <ReferenceLine y={def.baseline} stroke="#9b7a49" strokeWidth={1.6} strokeDasharray="6 5" label={{ value: '当前基线', position: 'insideTopRight', fill: '#806438', fontSize: 13 }} />}</LineChart></ResponsiveContainer></div> : <div className="chart-empty">等待第一批真实数据</div>}<p className="chart-caption">仅展示最近五分钟真实采样值；纵轴采用参数化固定最小跨度，避免把轻微传感器抖动夸大成剧烈变化。</p></section><section className="panel sensor-table"><PanelTitle kicker="数据来源" title="传感节点明细" icon={Database} /><div className="table-head"><span>指标</span><span>当前值</span><span>基线偏移</span><span>来源</span></div>{rows.map(([name, value, z, source]) => <div className="table-row" key={name}><strong>{name}</strong><span>{value}</span><span>{Number.isFinite(z) ? `${z >= 0 ? '+' : ''}${fmt(z, 2)} σ` : '暂未提供'}</span><span>{source}</span></div>)}<div className="freshness-note"><Info size={17} /><span>传感质量：{qualityLabel(status.safety?.sensor_quality)}；采样距今：{status.safety?.sensor_age_ms >= 0 ? `${Math.round(status.safety.sensor_age_ms / 1000)} 秒` : '未提供'}。未上报质量信息时，数值仅供核查。</span></div></section></div>;
}

function FusionPanel({ status }) {
  return <section className="panel unavailable-panel"><ShieldCheck size={36}/><h2>本地阈值与平台视觉提示</h2><p>环境数据由 S3 采集，P4 按有效通道与固定阈值处理报警。平台视觉结果仅供现场核查，执行器操作需在 P4 屏幕确认。</p><p>当前环境质量：{qualityLabel(status.safety?.sensor_quality)}。{hasFreshVision(status) ? status.vision.summary : '暂无有效视觉结论。'}</p></section>;
}

function VisionEvidence({ status }) {
  return <section className="panel"><h2>平台视觉结论</h2><p>{hasFreshVision(status) ? status.vision.summary : '等待平台返回有效分析结果'}</p><p>{hasFreshVision(status) ? status.vision.action : '现场图片由 MaixCAM Pro 上传到平台；本机人脸画面不用于现场分析。'}</p><p>视觉提示需人工核查，设备操作请在 P4 屏幕确认。</p></section>;
}

function ResponsePanel({ status, role, canActuate, onAction, onUnlock, onConnect, baseUrl }) {
  const actions = [
    { title: status.fan_on ? '关闭排风扇' : '开启排风扇', command: status.fan_on ? 'fan_off' : 'fan_on', icon: Fan, device: 'S3 小风扇', route: 'P4 → UART → S3', state: status.fan_on ? 'P4 命令镜像：开启' : 'P4 命令镜像：关闭' },
    { title: status.buzzer_on ? '关闭蜂鸣器' : '启动蜂鸣器', command: status.buzzer_on ? 'buzzer_off' : 'buzzer_on', icon: BellRinging, device: 'S3 蜂鸣器', route: 'P4 → UART → S3', state: status.buzzer_on ? 'P4 命令镜像：开启' : 'P4 命令镜像：关闭' },
    { title: status.door_open ? '关闭门禁' : '临时开门', command: status.door_open ? 'door_close' : 'door_open', icon: DoorOpen, device: 'SG90 模拟门禁', route: 'P4 → UART → S3', state: status.door_open ? 'P4 命令镜像：开启' : 'P4 命令镜像：关闭' },
  ];
  const unlocked = canActuate;
  const lockMessage = status.state !== 'live' ? '先连接当前 P4，才能查看状态。' : status.capabilities?.actuation !== true ? '设备未开放经过验证的远程联动接口，当前只读；现场请使用已验证的本地操作。' : '仅已验证教师可发起处置，每次动作仍需确认。';
  const lockTitle = status.state !== 'live' ? 'P4 未连接，现场控制不可用' : status.capabilities?.actuation !== true ? '远程联动未开放' : '请先验证教师权限';
  return <div className="response-layout"><section className="panel response-summary"><PanelTitle kicker="登录与回执" title="现场处置" icon={LockKey} /><h2>{unlocked ? '已登录，可发起命令' : lockTitle}</h2><p>{lockMessage}</p>{!unlocked && (status.state !== 'live' ? <button className="outline-primary" onClick={onConnect}><QrCode size={18} />连接当前 P4</button> : <button className="outline-primary" onClick={onUnlock}><Key size={18} />登录并验证教师权限</button>)}<dl className="node-command-target"><div><dt>当前节点</dt><dd>{status.node?.name || baseUrl || '未连接'}</dd></div><div><dt>命令入口</dt><dd>{baseUrl ? `${baseUrl}/api/action` : '未建立'}</dd></div><div><dt>回执边界</dt><dd>P4 受理，不代表物理执行完成</dd></div></dl><div className="access-summary"><span>准入通过 <strong>{status.state === 'live' ? fmt(status.briefing?.access_granted, 0) : '—'}</strong></span><span>准入拒绝 <strong>{status.state === 'live' ? fmt(status.briefing?.access_denied, 0) : '—'}</strong></span><span>传感告警 <strong>{status.state === 'live' ? fmt(status.briefing?.sensor_alarms, 0) : '—'}</strong></span></div></section><section className="panel action-list"><div className="list-header"><span>执行器</span><span>通信路径</span><span>当前命令镜像</span><span>操作</span></div>{actions.map((item) => { const Icon = item.icon; return <div className="action-row" key={item.command}><span><Icon size={20} /><span><strong>{item.device}</strong><small>{item.title}</small></span></span><span>{item.route}</span><span>{status.state === 'live' && status.capabilities?.actuation === true ? item.state : '状态未验证'}</span><button disabled={!unlocked} onClick={() => onAction(item)}>{item.title}</button></div>; })}<div className="receipt-note"><WarningCircle size={18} /><span>执行器操作入口在 P4 屏幕处置中心，经 UART 交由 S3 执行。Web 只记录事件确认；当前没有门磁或转速物理反馈。</span></div></section></div>;
}

function RecordsAndReports({ tab, setTab, session, records, snapshot, status, events, onPrint, onExportWord, role, notes, onNotes }) {
  const tabs = role === 'teacher' ? ['实验记录', '实验报告', '安全日报', '待审核'] : ['实验记录', '实验报告', '安全日报'];
  return <section className="page-view"><PageHeading kicker="实验档案" title="记录与报告" /><SubTabs items={tabs} active={tab} onChange={setTab} />{!session && tab !== '安全日报' ? <ReportEmpty /> : <>{tab === '实验记录' && <RecordsTable records={records.filter((item) => !item.example)} events={events} />}{tab === '实验报告' && <ReportDocument session={session} records={records} snapshot={snapshot} status={status} onPrint={onPrint} onExportWord={onExportWord} notes={notes} onNotes={onNotes} role={role} />}{tab === '待审核' && <ReviewQueue session={session} onOpen={() => setTab('实验报告')} />}</>}{tab === '安全日报' && <SafetyDaily status={status} events={events} />}</section>;
}

function ReportEmpty() {
  return <section className="panel report-empty"><FileText size={46} weight="duotone" /><h2>还没有可整理的实验</h2><p>先从实验库创建会话并记录步骤，系统才能按该实验生成报告。</p></section>;
}

function RecordsTable({ records, events }) {
  return <div className="records-layout"><section className="panel record-table"><div className="table-head"><span>编号</span><span>时间</span><span>步骤</span><span>记录内容</span><span>结果</span><span>来源</span></div>{records.map((record) => <div className="table-row" key={record.id}><strong>{record.id}</strong><span>{record.time}</span><span>{record.step}</span><span>{record.label}</span><span>{record.value}</span><span>{record.source}</span></div>)}{records.length === 0 && <div className="empty-row">当前实验还没有测量记录。</div>}</section><aside className="panel process-notes"><PanelTitle kicker="EVENTS" title="过程事件" icon={Rows} />{events.slice(0, 8).map((event) => <div key={event.id}><time>{event.time}</time><span><strong>{event.title}</strong><small>{event.detail}</small></span></div>)}</aside></div>;
}

function ReportDocument({ session, records, snapshot, status, onPrint, onExportWord, notes, onNotes, role }) {
  const formalRecords = records.filter((item) => !item.example);
  const completed = new Set(session.completedSteps || []);
  const live = status.state === 'live';
  const calculation = calculateExperiment(session, records);
  return <article className="report-document"><header><div><span>实验报告草稿 · {session.id}</span><h1>{session.title}</h1><p>学生：{session.owner?.name || '未填写'} · 学号：{session.owner?.account || '未填写'} · 开始时间：{new Date(session.startedAt).toLocaleString('zh-CN')}</p></div><div className="report-actions"><button className="solid-primary" onClick={onPrint}><Printer size={18} />打印 / 保存 PDF</button><button className="secondary" onClick={onExportWord}><DownloadSimple size={17} />导出 Word</button></div></header><ReportSection number="01" title="实验目的"><p>{session.goal}</p></ReportSection><ReportSection number="02" title="仪器与材料"><p>{session.instruments.length ? session.instruments.join('、') : '未填写'}</p></ReportSection><ReportSection number="03" title="实验步骤"><ol>{session.steps.map((step, index) => <li key={`${index}-${step}`} className={completed.has(index) ? 'done' : ''}>{step}<span>{completed.has(index) ? '已完成' : '未完成'}</span></li>)}</ol></ReportSection><ReportSection number="04" title="测量与过程数据">{formalRecords.length ? <div className="report-table"><span>时间</span><span>步骤</span><span>记录项目</span><span>结果</span>{formalRecords.map((record) => <React.Fragment key={record.id}><time>{record.time}</time><span>{record.step}</span><span>{record.label}</span><strong>{record.value}</strong></React.Fragment>)}</div> : <p className="report-missing">尚无正式测量记录。请先录入真实读数或观察结果。</p>}</ReportSection>{calculation && <ReportSection number="05" title="自动计算与数据结论">{calculation.empty ? <p className="report-missing">{calculation.empty}</p> : <><p>{calculation.summary}</p><div className="report-table"><span>组次</span><span>摆长</span><span>周期</span><span>计算 g</span>{calculation.trials.map((trial, index) => <React.Fragment key={trial.id}><span>第 {index + 1} 组</span><span>{trial.lengthCm.toFixed(2)} cm</span><span>{trial.period.toFixed(3)} s</span><strong>{trial.g.toFixed(3)} m/s²</strong></React.Fragment>)}</div><p className="calculation-method">{calculation.method}</p></>}</ReportSection>}<ReportSection number={calculation ? '06' : '05'} title="实验期间现场状态">{live ? <p>温度 {fmt(status.temperature)} °C，湿度 {fmt(status.humidity)}%，eCO₂ {fmt(status.co2_ppm, 0)} ppm，风险支持度 {percent(status.risk_fused)}。来源：P4 实时快照。</p> : <p className="report-missing">本次尚未采集 P4 环境快照，因此不形成环境或安全结论。</p>}</ReportSection><ReportSection number={calculation ? '07' : '06'} title="分析与结论"><div className="report-editor"><label>现象、误差与问题分析<textarea value={notes.analysis || ''} onChange={(event) => onNotes({ ...notes, analysis: event.target.value })} placeholder="结合实测数据说明现象、误差来源和排查过程" /></label><label>实验结论<textarea value={notes.conclusion || ''} onChange={(event) => onNotes({ ...notes, conclusion: event.target.value })} placeholder="写出由数据支持的结论，不确定内容请注明" /></label>{role === 'teacher' ? <label>教师批注<textarea value={notes.teacherComment || ''} onChange={(event) => onNotes({ ...notes, teacherComment: event.target.value })} placeholder="教师审核时填写" /></label> : <div className="teacher-comment-readonly"><strong>教师批注</strong><p>{notes.teacherComment || '待教师审核后显示；学生账号不能修改。'}</p></div>}</div></ReportSection></article>;
}

function SafetyDaily({ status, events }) {
  if (status.state !== 'live') return <section className="panel unavailable-panel"><FileText size={44} weight="duotone" /><h2>暂无运行摘要</h2><p>只有 P4 连接并开始上报环境、基线与事件后，才会生成安全日报；本页不会编造数据。</p></section>;
  const risk = hasNumericValue(status.risk_fused) ? Number(status.risk_fused) : null;
  const verdict = safetyVerdict(status).title;
  const verdictTone = safetyVerdict(status).tone;
  const evidenceGroups = [
    ['传感器证据组', status.risk_sensor, '烟雾、气体、温度告警'],
    ['自适应基线组', status.risk_baseline, status.baseline_ready ? '基线已稳定' : '仍在学习，未知度应提高'],
    ['视觉证据组', status.risk_vision, hasFreshVision(status) ? `平台视觉结果 ${status.vision.frame_id}` : '暂无图像证据'],
    ['环境负荷组', status.risk_load, '舒适度与环境偏移'],
  ];
  const flagTone = (value) => value === true ? 'on' : value === false ? 'off' : 'na';
  const flagLabel = (value, on, off) => value === true ? on : value === false ? off : '未报告';
  const alarms = [
    ['气体告警', status.gas_alarm, '告警', '正常', Gauge],
    ['烟雾告警', status.smoke_alarm, '告警', '正常', Wind],
    ['温度告警', status.temp_alarm, '告警', '正常', Thermometer],
  ];
  const actuators = [
    ['门禁', status.door_open, '开启', '关闭', DoorOpen],
    ['排风扇', status.fan_on, '开启', '关闭', Fan],
    ['蜂鸣器', status.buzzer_on, '开启', '关闭', BellRinging],
  ];
  const p4Events = status.briefing?.events?.filter(Boolean) || [];
  const timeline = [...(events || []).slice(0, 6), ...p4Events.slice(0, 3).map((title, index) => ({ id: `p4d-${index}`, time: 'P4', type: 'device', title, detail: '来自当前 P4 摘要接口' }))];
  return <article className="report-document daily"><header><div><span>安全摘要</span><h1>实验室运行摘要</h1><p>生成于 {new Date().toLocaleString('zh-CN')} · 来源：当前 P4 实时快照；未上报的数据不显示。</p></div></header><div className={`daily-verdict ${verdictTone}`}><ShieldCheck size={24} weight="duotone" /><div><strong>{verdict}</strong><span>风险支持度 {percent(risk)}，表示多路证据对风险命题的支持程度，不是事故发生概率。</span></div></div><ReportSection number="01" title="环境状况"><p>温度 {fmt(status.temperature)} °C，湿度 {fmt(status.humidity)}%，eCO₂ {fmt(status.co2_ppm, 0)} ppm，TVOC {fmt(status.tvoc_ppb, 0)} ppb，烟雾原始值 {fmt(status.smoke_raw, 0)}。{status.baseline_ready ? '自适应基线已稳定，可对照偏移判断异常。' : '自适应基线仍在学习，偏移判断暂不参与风险。'}</p></ReportSection><ReportSection number="02" title="风险支持度与证据分组">{evidenceGroups.map(([name, value, note]) => <div className="fusion-source" key={name}><div><strong>{name}</strong><span>{note}</span></div><progress value={hasNumericValue(value) ? Math.max(0, Math.min(1, Number(value))) : undefined} max="1" /><b>{percent(value)}</b></div>)}<p className="chart-caption">未知度与冲突度尚未由现有 P4 Web API 导出，本页不编造数值。</p></ReportSection><ReportSection number="03" title="传感器与执行器"><div className="daily-flag-list">{alarms.map(([name, value, on, off, Icon]) => <span key={name} className={`daily-flag ${flagTone(value)}`}><Icon size={15} /><strong>{name}</strong><em>{flagLabel(value, on, off)}</em></span>)}{actuators.map(([name, value, on, off, Icon]) => <span key={name} className="daily-flag"><Icon size={15} /><strong>{name}</strong><em>{flagLabel(value, on, off)}</em></span>)}</div><p className="chart-caption">红色表示告警或异常；执行器为 P4 命令镜像，仅表示最近一次下发状态，不代表物理执行完成。</p></ReportSection><ReportSection number="04" title="巡检与准入"><p>巡检 {fmt(status.briefing?.patrols, 0)} 次，视觉异常 {fmt(status.briefing?.vision_abnormal, 0)} 次，准入通过 {fmt(status.briefing?.access_granted, 0)} 次，拒绝 {fmt(status.briefing?.access_denied, 0)} 次，传感告警 {fmt(status.briefing?.sensor_alarms, 0)} 次。当前场景：{status.scene || '未判断'}。</p></ReportSection><ReportSection number="05" title="事件时间线">{timeline.length ? <div className="daily-events">{timeline.map((event) => <div className="ledger-row" key={event.id}><time>{event.time}</time><span className={`event-mark ${event.type}`} /><div><strong>{event.title}</strong>{event.detail && <p>{event.detail}</p>}</div></div>)}</div> : <p className="report-missing">当前没有已记录的事件。</p>}</ReportSection></article>;
}

function ReviewQueue({ session, onOpen }) {
  return <section className="review-queue panel"><div className="list-header"><span>实验</span><span>学生</span><span>进度</span><span>数据完整性</span><span>操作</span></div><div className="review-row"><strong>{session.title}</strong><span>{session.owner.name}</span><span>{session.currentStep + 1}/{session.steps.length}</span><span>待完成</span><button onClick={onOpen}>进入复核</button></div></section>;
}

function SystemCenter({ tab, setTab, status, instrument, baseUrl, shareUrl, qrDataUrl, privateGateway, onProbeGateway, onConnect, onForget, onIdentity, user, accounts, teacherAdminAuthenticated, teacherControlAuthorized, currentNodeId, currentNodeLabel, onToggleAccount }) {
  const tabs = ['设备状态', '局域网服务', '扫码连接', '我的账号', ...(teacherAdminAuthenticated ? ['节点管理'] : [])];
  return <section className="page-view"><PageHeading kicker="设备与账号" title="连接与权限" description="这里仅显示真实已连接的 P4、S3、MaixCAM Pro 与局域网服务；未接入仪器不会生成模拟数据。" /><SubTabs items={tabs} active={tab} onChange={setTab} />{tab === '设备状态' && <DeviceTable status={status} privateGateway={privateGateway} />}{tab === '局域网服务' && <PrivateGatewayPanel gateway={privateGateway} onProbe={onProbeGateway} user={user} currentNodeLabel={currentNodeLabel} />}{tab === '扫码连接' && <QrConnectPanel baseUrl={baseUrl} shareUrl={shareUrl} qrDataUrl={qrDataUrl} onConnect={onConnect} onForget={onForget} />}{tab === '我的账号' && <IdentityPanel user={user} status={status} accounts={accounts} teacherAdminAuthenticated={teacherAdminAuthenticated} teacherControlAuthorized={teacherControlAuthorized} currentNodeId={currentNodeId} currentNodeLabel={currentNodeLabel} onIdentity={onIdentity} onToggleAccount={onToggleAccount} />}{tab === '节点管理' && teacherAdminAuthenticated && <NodeFleetPanel status={status} gateway={privateGateway} />}</section>;
}

function DeviceTable({ status, privateGateway }) {
  const rows = [
    ['ESP32-P4 中控', status.connected ? '在线' : '未连接', status.connected ? '实时状态、Web、处置命令' : '无现场数据', status.lastUpdated ? clockLabel(status.lastUpdated) : '—'],
    ['ESP32-S3 传感节点', status.connected && status.safety?.sensor_quality === 'valid' ? '有效采样' : '数据待验证', '预热、滤波、基线输入', status.safety?.sensor_age_ms >= 0 ? `${Math.round(status.safety.sensor_age_ms / 1000)} 秒前` : '未上报采样时间'],
    ['MaixCAM Pro 巡检节点', status.vision?.ready === true ? '已连接' : '未验证', 'MaixCAM Pro 独立现场证据', hasFreshVision(status) ? `${Math.round(status.vision.age_ms / 1000)} 秒前` : '—'],
    ['小安 AI 网关', privateGateway.status === 'online' ? '在线' : '可选', '对话、知识检索、数据解释、报告整理', privateGateway.status === 'online' ? `${privateGateway.latency} ms` : '未连接'],
  ];
  return <section className="panel device-table"><div className="table-head"><span>节点</span><span>状态</span><span>能力</span><span>最近数据</span></div>{rows.map((row) => <div className="table-row" key={row[0]}><strong>{row[0]}</strong><span className={row[1] === '在线' ? 'online-text' : ''}>{row[1]}</span><span>{row[2]}</span><span>{row[3]}</span></div>)}</section>;
}

function PrivateGatewayPanel({ gateway, onProbe, user, currentNodeLabel }) {
  const [url, setUrl] = useState(gateway.url || '');
  const online = gateway.status === 'online';
  const services = [['实验协作入口', online ? '实验中心 → 当前实验 → 小安实验协作' : '待连接', '仍可按本地知识卡完成步骤与记录'], ['实验知识与报告', online ? gateway.model : 'Qwen3-4B + 本地 RAG 方案', 'P4 / SD 基础知识卡'], ['账号与权限', online ? '网关 SQLite 账号与 PIN 会话' : '网关离线，账号操作不可用', '学生固定当前 P4'], ['节点目录', online ? '教师管理员可查看节点目录' : '尚未连接', '学生不提供跨节点访问']];
  return <div className="private-gateway-layout"><section className="panel gateway-summary"><div className={`gateway-icon ${online ? 'online' : ''}`}>{online ? <CloudCheck size={34} /> : <CloudSlash size={34} />}</div><span className="section-kicker">LAN AI GATEWAY</span><h2>{online ? '局域网私有网关已连接' : '私有化网关未在线'}</h2><p>电脑或局域网服务器负责高质量流式语音、实验 Agent、知识检索、报告归档和服务端身份；P4 继续负责现场安全、界面和执行器链路。</p><label>网关地址<div className="inline-input"><input value={url} onChange={(event) => setUrl(event.target.value)} placeholder="http://192.168.x.x:8765" /><button onClick={() => onProbe(url)}>测试连接</button></div></label>{gateway.error && <span className="form-error">{gateway.error}</span>}<div className="node-scope-card"><strong>{user.role === 'teacher' ? '教师管理员：多个节点' : '学生个人：一个节点'}</strong><span>{user.role === 'teacher' ? '教师 PIN 验证后，节点目录和跨节点告警由网关统一提供。' : `学生账号只使用 ${currentNodeLabel}，页面不会提供节点切换。`}</span></div></section><section className="panel service-table"><div className="table-head"><span>职责</span><span>网关能力</span><span>网关离线时</span></div>{services.map(([name, value, fallback]) => <div className="table-row" key={name}><strong>{name}</strong><span>{value}</span><span>{fallback}</span></div>)}<div className="architecture-note"><Network size={20} /><p><strong>权限边界：</strong>学生账号固定一台 P4；教师就是管理员，PIN 验证后可进入多节点目录。扫码进入某台 P4 不等于获得教师权限。</p></div><div className="architecture-note"><ShieldCheck size={20} /><p><strong>断网自洽：</strong>无公网但网关在线时，语音、RAG 和报告仍在局域网运行；网关也离线时，P4 保留安全监管、手动处置、本地知识卡和记录。</p></div></section></div>;
}

function NodeFleetPanel({ status, gateway }) {
  const online = gateway.status === 'online';
  return <section className="panel fleet-panel"><PanelTitle kicker="ADMIN ONLY" title="P4 节点目录" icon={Network} /><div className="fleet-summary"><span>网关状态<strong>{online ? '在线' : '未在线'}</strong></span><span>已确认节点<strong>{status.node?.id ? '1' : '0'}</strong></span><span>跨节点数据<strong>{online ? '等待 /nodes 接口' : '不可用'}</strong></span></div>{status.node?.id ? <div className="fleet-row"><span className={`status-dot ${status.connected ? 'online' : 'offline'}`} /><strong>{status.node.name || status.node.id}</strong><span>{status.node.id}</span><span>{status.connected ? '当前在线节点' : '最近绑定节点'}</span></div> : <div className="empty-row">当前没有可确认的 P4 节点。页面不会伪造其他实验室。</div>}<div className="freshness-note"><Info size={17} /><span>正式多节点由私有网关保存稳定 node_id、位置、能力、最后心跳和账号归属；浏览器不直接轮询一组任意 IP。</span></div></section>;
}

function QrConnectPanel({ baseUrl, shareUrl, qrDataUrl, onConnect, onForget }) {
  return <div className="qr-connect-layout"><section className="panel qr-panel"><div className="qr-box">{qrDataUrl ? <img src={qrDataUrl} alt="P4 局域网入口二维码" /> : <QrCode size={86} weight="thin" />}</div><div><span className="section-kicker">手机访问</span><h2>{qrDataUrl ? '扫码进入当前 P4' : '连接 P4 后生成二维码'}</h2><p>手机与 P4 需处于同一热点或局域网。可填写 P4 屏幕显示的 IP，系统会自动补全 http://。</p>{shareUrl && <code>{shareUrl}</code>}<div className="button-row"><button className="solid-primary" onClick={onConnect}><LinkSimple size={18} />{baseUrl ? '重新连接' : '连接 P4'}</button>{baseUrl && <button className="secondary" onClick={onForget}>忘记此设备</button>}</div></div></section><section className="panel connection-truth"><PanelTitle kicker="真实能力" title="当前连接" icon={Broadcast} /><dl><div><dt>P4 地址</dt><dd>{baseUrl || '未配置'}</dd></div><div><dt>现场数据</dt><dd>{baseUrl ? '/api/status' : '未接入'}</dd></div><div><dt>巡检图</dt><dd>{baseUrl ? '/api/patrol.jpg' : '未接入'}</dd></div><div><dt>物理控制</dt><dd>设备能力与教师权限均验证后才可下发</dd></div></dl><div className="freshness-note"><Info size={17} /><span>二维码指向 P4 当前局域网地址；切换热点后应使用 P4 新 IP 重新绑定。</span></div></section></div>;
}

function IdentityPanel({ user, status, accounts, teacherAdminAuthenticated, teacherControlAuthorized, currentNodeLabel, onIdentity, onToggleAccount }) {
  const event = status.identity_event || {};
  const eventFresh = status.state === 'live' && event.seq > 0 && event.age_ms >= 0 && event.age_ms <= 15000;
  const canManage = teacherAdminAuthenticated;
  const listedAccounts = canManage ? accounts : accounts.filter((item) => item.id === user.id);
  const ability = user.role === 'teacher' ? (teacherAdminAuthenticated ? '教师管理员 · 多节点管理与现场处置' : '教师人脸审阅，待 PIN 登录') : user.role === 'student' ? '当前节点实验、记录与现场处置' : '未登录，只读浏览';
  return <div className="identity-workspace"><div className="identity-layout"><section className="panel identity-domain"><Fingerprint size={36} weight="duotone" /><span className="section-kicker">现场准入</span><h2>P4 本地人脸</h2><dl><div><dt>最近验证</dt><dd>{eventFresh ? `${event.name || '已注册人员'} · ${Math.round(Number(event.confidence || 0) * 100)}%` : status.state === 'live' ? '等待 P4 主动验证' : 'P4 未连接'}</dd></div><div><dt>准入通过</dt><dd>{status.state === 'live' ? `${fmt(status.briefing?.access_granted, 0)} 次` : '—'}</dd></div><div><dt>节点</dt><dd>{currentNodeLabel}</dd></div></dl></section><section className="panel identity-domain"><IdentificationCard size={36} weight="duotone" /><span className="section-kicker">Web 账号</span><h2>{user.role === 'guest' ? '尚未登录' : user.name}</h2><dl><div><dt>账号</dt><dd>{user.account || '—'}</dd></div><div><dt>管理范围</dt><dd>{user.role === 'teacher' ? '多个 P4 节点' : user.nodeLabel || currentNodeLabel}</dd></div><div><dt>当前能力</dt><dd>{ability}</dd></div></dl><button className="outline-primary" onClick={onIdentity}><IdentificationCard size={18} />登录或建号</button></section></div><section className="panel account-directory"><div className="account-directory-head"><div><span className="section-kicker">{canManage ? 'TEACHER ADMIN' : 'CURRENT NODE'}</span><h2>{canManage ? '账号与节点归属' : '我的账号'}</h2></div><span>{listedAccounts.length} 个账号</span></div>{listedAccounts.length ? <div className="account-list"><div className="list-header"><span>姓名 / 账号</span><span>角色</span><span>节点</span><span>状态</span></div>{listedAccounts.map((item) => <div className="account-row" key={item.id}><span><strong>{item.name}</strong><small>{item.account} · {item.group || '未分组'}</small></span><span>{item.role === 'teacher' ? '教师管理员' : '学生'}</span><span>{item.role === 'teacher' ? '多节点' : item.nodeLabel || '节点未标记'}</span><span>{canManage ? <button className={item.enabled ? 'status-button enabled' : 'status-button'} onClick={() => onToggleAccount(item.id, !item.enabled)}>{item.enabled ? '已启用' : '已停用'}</button> : item.enabled ? '已启用' : '已停用'}</span></div>)}</div> : <div className="empty-row">当前还没有可用账号。教师账号可直接创建；学生账号需先连接所属 P4。</div>}<div className="freshness-note"><WarningCircle size={17} /><span>账号和 PIN 会话由局域网网关保存；清除浏览器缓存不会删除账号。</span></div></section></div>;
}

function NewExperimentDialog({ initialTemplateId, onClose, onCreate, role }) {
  const modalRef = useModalLifecycle(onClose);
  const [stage, setStage] = useState(0);
  const [error, setError] = useState('');
  const [draft, setDraft] = useState(() => ({ ...findTemplate(initialTemplateId), templateId: initialTemplateId }));
  const [stepText, setStepText] = useState(draft.steps.join('\n'));
  const selectTemplate = (id) => { const item = findTemplate(id); setDraft({ ...item, templateId: id }); setStepText(item.steps.join('\n')); setError(''); };
  const normalizedSteps = () => stepText.split('\n').map((line) => line.trim()).filter(Boolean);
  const next = () => {
    setError('');
    if (stage === 0) { setStage(1); return; }
    const steps = normalizedSteps();
    if (!draft.title.trim()) { setError('请填写实验名称'); return; }
    if (!draft.goal.trim()) { setError('请填写实验目的'); return; }
    if (!Number.isFinite(draft.duration) || draft.duration < 5 || draft.duration > 480) { setError('预计时长应为 5 至 480 分钟'); return; }
    if (!steps.length) { setError('至少保留一个实验步骤'); return; }
    if (!draft.dataFields.length) { setError('至少保留一个记录项目'); return; }
    setDraft((item) => ({ ...item, steps }));
    setStage(2);
  };
  const create = () => { const steps = normalizedSteps(); if (!steps.length) { setError('至少保留一个实验步骤'); setStage(1); return; } onCreate({ ...draft, steps }); };
  const templates = experimentTemplates.filter((item) => item.id !== 'blank');
  return <div className="modal-backdrop"><section ref={modalRef} className="modal large-modal" role="dialog" aria-modal="true" aria-labelledby="create-experiment-title" aria-describedby="create-experiment-help"><header><div><span className="section-kicker">建立实验</span><h2 id="create-experiment-title">选择并确认实验计划</h2></div><button className="icon-button" onClick={onClose} aria-label="关闭创建实验窗口"><X size={22} /></button></header><div className="wizard-steps">{['选择实验', '确认计划', '开始记录'].map((item, index) => <span key={item} className={index === stage ? 'active' : index < stage ? 'done' : ''}><i>{index < stage ? <Check size={12} /> : index + 1}</i>{item}</span>)}</div><div className="modal-body wizard-body"><p id="create-experiment-help" className="wizard-help">实验内容来自本地知识库；开始前可以调整，后续记录与报告都会归到同一会话。</p>{error && <div className="form-error error-banner" role="alert">{error}</div>}{stage === 0 && <div className="wizard-template-grid">{templates.map((item) => { const linked = item.linkedKnowledgeIds.map(findKnowledgeCard).filter(Boolean); return <button key={item.id} className={draft.templateId === item.id ? 'active' : ''} onClick={() => selectTemplate(item.id)}><span className="domain-tag">{item.category}</span><strong>{item.title}</strong><p>{item.goal}</p><small>{item.steps.length} 步 · {linked.length} 张知识卡 · 约 {item.duration} 分钟</small></button>; })}<button className={draft.templateId === 'blank' ? 'active' : ''} onClick={() => selectTemplate('blank')}><span className="domain-tag">自定义</span><strong>建立自己的实验</strong><p>由你填写目的、步骤和记录项目。</p><small>适合知识库中暂未收录的实验</small></button></div>}{stage === 1 && <div className="form-grid"><label>实验名称<input value={draft.title} maxLength={80} onChange={(event) => setDraft({ ...draft, title: event.target.value })} /></label><label>学科<select value={draft.category} onChange={(event) => setDraft({ ...draft, category: event.target.value })}>{['电子', '嵌入式', '物理', '化学', '通用'].map((item) => <option key={item}>{item}</option>)}</select></label><label className="span-2">实验目的<textarea value={draft.goal} maxLength={500} onChange={(event) => setDraft({ ...draft, goal: event.target.value })} /></label><label>预计时长（分钟）<input type="number" min="5" max="480" value={draft.duration} onChange={(event) => setDraft({ ...draft, duration: Number(event.target.value) })} /></label><label>仪器与材料<input value={draft.instruments.join('、')} onChange={(event) => setDraft({ ...draft, instruments: event.target.value.split(/[、,，]/).map((item) => item.trim()).filter(Boolean) })} /></label><label className="span-2">实验步骤（每行一步）<textarea className="steps-textarea" value={stepText} onChange={(event) => setStepText(event.target.value)} /></label><label className="span-2">需要记录的项目<input value={draft.dataFields.join('、')} onChange={(event) => setDraft({ ...draft, dataFields: event.target.value.split(/[、,，]/).map((item) => item.trim()).filter(Boolean) })} /></label><details className="advanced-config span-2"><summary>高级设置：数据来源与知识卡</summary><p>推荐配置已经从模板带入。只有确实接入对应设备时再更改。</p><div className="linked-card-list">{knowledgeCards.filter((card) => card.domain === draft.category || draft.linkedKnowledgeIds.includes(card.id)).slice(0, 8).map((card) => <label key={card.id}><input type="checkbox" checked={draft.linkedKnowledgeIds.includes(card.id)} onChange={(event) => setDraft({ ...draft, linkedKnowledgeIds: event.target.checked ? [...draft.linkedKnowledgeIds, card.id] : draft.linkedKnowledgeIds.filter((id) => id !== card.id) })} />{card.title}</label>)}</div></details></div>}{stage === 2 && <div className="creation-summary"><Flask size={48} weight="duotone" /><span className="domain-tag">{draft.category}</span><h2>{draft.title}</h2><p>{draft.goal}</p><dl><div><dt>实验步骤</dt><dd>{draft.steps.length} 步，可前后切换和补录</dd></div><div><dt>记录项目</dt><dd>{draft.dataFields.join('、')}</dd></div><div><dt>知识卡片</dt><dd>{draft.linkedKnowledgeIds.length} 张本地卡片</dd></div><div><dt>报告归属</dt><dd>{role === 'teacher' ? '教师审阅会话' : '当前学生账号'}</dd></div></dl><div className="knowledge-note"><Info size={19} /><p>实验报告可直接打印或保存为 PDF；JSON 只保留在“更多”菜单作为原始数据备份。</p></div></div>}</div><footer><button className="secondary" onClick={stage === 0 ? onClose : () => { setStage((value) => value - 1); setError(''); }}>{stage === 0 ? '取消' : '上一步'}</button>{stage < 2 ? <button className="solid-primary" onClick={next}>下一步 <ArrowRight size={17} /></button> : <button className="solid-primary" onClick={create}><Check size={18} />创建并开始记录</button>}</footer></section></div>;
}

function ConnectionDialog({ initialUrl, shareUrl, qrDataUrl, onClose, onConnect }) {
  const modalRef = useModalLifecycle(onClose);
  const [url, setUrl] = useState(initialUrl || '');
  const [testing, setTesting] = useState(false);
  const [error, setError] = useState('');
  const submit = async () => { setTesting(true); setError(''); try { await onConnect(url); onClose(); } catch (err) { setError(err.message); } finally { setTesting(false); } };
  return <div className="modal-backdrop"><section ref={modalRef} className="modal connection-modal" role="dialog" aria-modal="true" aria-labelledby="connection-title" aria-describedby="connection-help"><header><div><span className="section-kicker">连接设备</span><h2 id="connection-title">连接当前 P4</h2></div><button className="icon-button" onClick={onClose} aria-label="关闭连接窗口"><X size={22} /></button></header><div className="modal-body connection-body"><div className="qr-box small">{qrDataUrl ? <img src={qrDataUrl} alt="P4 入口二维码" /> : <QrCode size={72} weight="thin" />}</div><div><p id="connection-help">在 P4 的“远程后台”页面查看实际 IP。可以直接输入纯 IP，例如 10.115.225.18。</p><label>P4 局域网地址<div className="url-prefix"><WifiHigh size={18} /><input value={url} onChange={(event) => setUrl(event.target.value)} placeholder="10.115.225.18" inputMode="url" /></div></label>{error && <span className="form-error" role="alert">{error}</span>}{shareUrl && <code>{shareUrl}</code>}</div></div><footer><button className="secondary" onClick={onClose}>取消</button><button className="solid-primary" onClick={submit} disabled={testing || !url.trim()}>{testing ? <Activity className="spin" size={18} /> : <LinkSimple size={18} />}{testing ? '正在测试' : '测试并绑定'}</button></footer></section></div>;
}

function IdentityDialog({ user, gatewayInitialized, currentNodeId, currentNodeLabel, onClose, onCreateAccount, onLogin, onLogout }) {
  const modalRef = useModalLifecycle(onClose);
  const canCreate = gatewayInitialized === false || gatewayInitialized === true;
  const [mode, setMode] = useState(gatewayInitialized === false ? 'create' : 'login');
  const [account, setAccount] = useState('');
  const [pin, setPin] = useState('');
  const [confirmPin, setConfirmPin] = useState('');
  const [draft, setDraft] = useState(() => ({
    role: gatewayInitialized === false ? 'teacher' : 'student',
    name: '', account: '', group: '', pin: '', setupCode: '',
  }));
  const [working, setWorking] = useState(false);
  const [error, setError] = useState('');
  const createRole = gatewayInitialized === false ? 'teacher' : draft.role;
  useEffect(() => {
    if (gatewayInitialized === false) {
      setDraft((current) => ({ ...current, role: 'teacher' }));
    }
  }, [gatewayInitialized]);
  const chooseMode = (next) => { setMode(next); setError(''); setPin(''); setConfirmPin(''); };
  const login = async () => {
    setWorking(true); setError('');
    try { await onLogin(account, pin); } catch (err) { setError(err.message); } finally { setWorking(false); }
  };
  const create = async () => {
    setError('');
    if (!draft.name.trim()) { setError(createRole === 'teacher' ? '请填写教师姓名' : '请填写学生姓名'); return; }
    if (!draft.account.trim()) { setError(createRole === 'teacher' ? '请填写工号' : '请填写学号'); return; }
    if (!/^\d{4,12}$/.test(draft.pin)) { setError('PIN 必须为 4 至 12 位数字'); return; }
    if (createRole === 'teacher' && !draft.setupCode.trim()) { setError('请填写教师安全码'); return; }
    if (draft.pin !== confirmPin) { setError('两次输入的 PIN 不一致'); return; }
    setWorking(true);
    try {
      await onCreateAccount({ ...draft, role: createRole });
    } catch (err) { setError(err.message); } finally { setWorking(false); }
  };
  const nodeUnavailableForMode = !currentNodeId && mode === 'create' && createRole === 'student';
  return (
    <div className="modal-backdrop"><section ref={modalRef} className="modal identity-modal" role="dialog" aria-modal="true" aria-labelledby="identity-title" aria-describedby="identity-help">
      <header><div><span className="section-kicker">实验身份</span><h2 id="identity-title">学生登录或教师管理</h2></div><button className="icon-button" onClick={onClose} aria-label="关闭身份窗口"><X size={22} /></button></header>
      <div className="identity-tabs" role="group" aria-label="账号操作"><button className={mode === 'login' ? 'active' : ''} onClick={() => chooseMode('login')}><SignIn size={17} />账号登录</button>{canCreate && <button className={mode === 'create' ? 'active' : ''} onClick={() => chooseMode('create')}><UserPlus size={17} />{gatewayInitialized === false ? '初始化教师' : '创建学生'}</button>}</div>
      <div className="modal-body">
        <p id="identity-help" className="identity-help">账号与 PIN 保存在局域网网关。换设备或清除浏览器数据后，直接输入已有账号登录。教师建号还需要一次性安全码。</p>
        {error && <div className="form-error error-banner" role="alert">{error}</div>}
        {nodeUnavailableForMode && <div className="form-error error-banner" role="alert">创建学生账号需要连接所属 P4。教师账号可在未连接 P4 时登录。</div>}
        {mode === 'login' && <div className="form-grid"><label className="span-2">账号 / 学号 / 工号<input value={account} autoComplete="username" onChange={(eventValue) => setAccount(eventValue.target.value)} placeholder="输入已创建的账号" /></label><label className="span-2">账号 PIN<input type="password" inputMode="numeric" autoComplete="current-password" value={pin} onChange={(eventValue) => setPin(eventValue.target.value.replace(/\D/g, '').slice(0, 12))} placeholder="4 至 12 位数字" /></label></div>}
        {mode === 'create' && <div className="form-grid"><label>账号角色<select value={createRole} disabled={gatewayInitialized !== false} onChange={(eventValue) => setDraft({ ...draft, role: eventValue.target.value })}>{gatewayInitialized === false ? <option value="teacher">教师</option> : <option value="student">学生</option>}</select></label><label>{createRole === 'teacher' ? '教师姓名' : '学生姓名'}<input value={draft.name} autoComplete="name" onChange={(eventValue) => setDraft({ ...draft, name: eventValue.target.value })} /></label><label>{createRole === 'teacher' ? '工号' : '学号'}<input value={draft.account} autoComplete="username" onChange={(eventValue) => setDraft({ ...draft, account: eventValue.target.value })} /></label><label>班级 / 课程<input value={draft.group} onChange={(eventValue) => setDraft({ ...draft, group: eventValue.target.value })} placeholder="例如：物理实验 A 班" /></label>{createRole === 'teacher' && <label className="span-2">教师安全码<input type="password" value={draft.setupCode || ''} onChange={(eventValue) => setDraft({ ...draft, setupCode: eventValue.target.value })} placeholder="一次性安全码" /></label>}<label>设置 PIN<input type="password" inputMode="numeric" autoComplete="new-password" value={draft.pin} onChange={(eventValue) => setDraft({ ...draft, pin: eventValue.target.value.replace(/\D/g, '').slice(0, 12) })} placeholder="4 至 12 位数字" /></label><label>确认 PIN<input type="password" inputMode="numeric" autoComplete="new-password" value={confirmPin} onChange={(eventValue) => setConfirmPin(eventValue.target.value.replace(/\D/g, '').slice(0, 12))} /></label><div className="node-binding-summary span-2"><Network size={19} /><span>{createRole === 'teacher' ? '教师权限' : '学生节点归属'}</span><strong>{createRole === 'teacher' ? '可接入多个 P4 节点' : currentNodeLabel}</strong><small>{createRole === 'teacher' ? '创建后可在系统里管理多个 P4' : currentNodeId || '尚未连接'}</small></div></div>}
      </div>
      <footer>{user.role !== 'guest' && <button className="secondary logout-button" onClick={onLogout}><SignOut size={17} />退出当前账号</button>}<span className="footer-spacer" /><button className="secondary" onClick={onClose}>取消</button>{mode === 'login' && <button className="solid-primary" onClick={login} disabled={working || !account.trim() || !pin}><SignIn size={18} />{working ? '正在验证' : '登录工作台'}</button>}{mode === 'create' && <button className="solid-primary" onClick={create} disabled={working || (createRole === 'student' && !currentNodeId)}><UserPlus size={18} />{working ? '正在创建' : '创建并登录'}</button>}</footer>
    </section></div>
  );
}

function ConfirmActionDialog({ request, onCancel, onConfirm, live }) {
  const modalRef = useModalLifecycle(onCancel);
  return <div className="modal-backdrop"><section ref={modalRef} className="modal confirm-modal" role="alertdialog" aria-modal="true" aria-labelledby="action-title" aria-describedby="action-description"><header><div><span className="section-kicker">教师管理员操作</span><h2 id="action-title">确认下发现场命令</h2></div><button className="icon-button" onClick={onCancel} aria-label="关闭命令确认窗口"><X size={22} /></button></header><div className="modal-body"><WarningCircle size={48} weight="duotone" /><h3>{request.title}</h3><dl className="confirm-route"><div><dt>目标设备</dt><dd>{request.device || '当前 P4 节点'}</dd></div><div><dt>下发链路</dt><dd>{request.route || 'Web → P4'}</dd></div></dl><p id="action-description">{live ? '命令将发送到当前 P4。现有接口只能确认 P4 接受命令，无法确认执行器物理动作。' : '当前未连接 P4，命令不会下发。'}</p></div><footer><button className="secondary" onClick={onCancel}>取消</button><button className="danger-button" onClick={onConfirm} disabled={!live}>确认下发</button></footer></section></div>;
}

function PageHeading({ kicker, title, description, actions }) { return <header className="page-heading"><div><span className="section-kicker">{kicker}</span><h1>{title}</h1>{description && <p>{description}</p>}</div>{actions && <div className="page-heading-actions">{actions}</div>}</header>; }
function PanelTitle({ kicker, title, icon: Icon }) { return <div className="panel-title"><div><span className="section-kicker">{kicker}</span><h3>{title}</h3></div>{Icon && <Icon size={22} weight="duotone" />}</div>; }
function SubTabs({ items, active, onChange }) { return <div className="sub-tabs" role="group" aria-label="页面内容切换">{items.map((item) => <button type="button" key={item} className={active === item ? 'active' : ''} aria-pressed={active === item} onClick={() => onChange(item)}>{item}</button>)}</div>; }
function ChartTooltip({ active, payload, label, unit = '' }) { if (!active || !payload?.length) return null; return <div className="chart-tooltip"><strong>{label}</strong>{payload.map((item) => <span key={item.dataKey} style={{ color: item.color }}>{item.name}: {fmt(item.value, 3)} {unit}</span>)}</div>; }
function ReportSection({ number, title, children }) { return <section className="report-section"><div className="report-section-number">{number}</div><div><h2>{title}</h2>{children}</div></section>; }

class AppErrorBoundary extends React.Component {
  constructor(props) {
    super(props);
    this.state = { error: null };
  }

  static getDerivedStateFromError(error) {
    return { error };
  }

  clearAndReload = () => {
    try { window.localStorage.removeItem(APP_STATE_KEY); } catch {}
    window.location.reload();
  };

  render() {
    if (!this.state.error) return this.props.children;
    return (
      <main className="fatal-shell">
        <section className="fatal-card">
          <WarningCircle size={44} weight="duotone" />
          <span className="section-kicker">页面恢复</span>
          <h1>工作台没有正常打开</h1>
          <p>多数情况是浏览器保存了旧版实验状态。清除本页面缓存后会重新载入，不会删除网关里的账号和 P4 数据。</p>
          <code>{this.state.error?.message || '未知前端错误'}</code>
          <div className="button-row">
            <button className="solid-primary" onClick={this.clearAndReload}>清除页面缓存并重载</button>
            <button className="secondary" onClick={() => window.location.reload()}>仅重新加载</button>
          </div>
        </section>
      </main>
    );
  }
}

const sourceLabel = (id) => ({ manual: '手动记录', p4: 'P4 环境', scpi: '示波器', evidence: '图像证据' }[id] || id);
const sourceDescription = (id) => ({ manual: '学生或教师录入读数和观察', p4: '自动附加实验期间环境快照', scpi: '通过电脑 PyVISA / SCPI 网关读取', evidence: '关联 MaixCAM Pro 事件或人工请求图像' }[id] || '');
const knowledgeHint = (session) => {
  const card = findKnowledgeCard(session.linkedKnowledgeIds[0]);
  if (!card) return '当前实验没有绑定知识卡。请先确认步骤、安全边界和需要记录的数据。';
  return `${card.title}：${card.summary} 当前指导会引用这张离线卡片，并结合本步骤和真实数据回答。`;
};
const buildReport = (session, records, snapshot, p4Status, events) => ({
  schema: 'labguardian.experiment.report.v2',
  generated_at: new Date().toISOString(), session,
  measurements: records.filter((item) => !item.example),
  instrument_snapshot: records.some((item) => !item.example && item.source !== '学生手动记录') && session.dataSources.includes('scpi') ? snapshot.metrics : null,
  environment_snapshot: p4Status?.state === 'live' ? { temperature: p4Status.temperature, humidity: p4Status.humidity, co2_ppm: p4Status.co2_ppm, tvoc_ppb: p4Status.tvoc_ppb, smoke_raw: p4Status.smoke_raw, risk_support: p4Status.risk_fused, source: p4Status.sourceLabel, captured_at: p4Status.lastUpdated } : null,
  knowledge_references: session.linkedKnowledgeIds.map(findKnowledgeCard).filter(Boolean).map(({ id, title, origin, version, sources }) => ({ id, title, origin, version, sources })),
  events,
  conclusion: '', teacher_comment: '',
});

createRoot(document.getElementById('root')).render(<AppErrorBoundary><App /></AppErrorBoundary>);
