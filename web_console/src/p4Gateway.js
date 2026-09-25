const STORAGE_KEY = 'labguardian.v4.p4.baseUrl';

const isPreviewHost = () => ['localhost', '127.0.0.1'].includes(window.location.hostname);
// The LAN gateway serves the workbench on port 8000.  It is deliberately not
// a P4 API endpoint, so opening the gateway directly must never make the UI
// probe gateway/api/status and report a misleading P4 404.
const isLanGatewayHost = () => window.location.port === '8000'
  || window.location.hostname.toLowerCase() === 'labguardian-gateway.local';

const isGatewayUrl = (candidate) => {
  if (!candidate) return false;
  try {
    const parsed = new URL(candidate, window.location.origin);
    return parsed.port === '8000' || parsed.hostname.toLowerCase() === 'labguardian-gateway.local';
  } catch {
    return false;
  }
};

export const makeUnavailableStatus = (overrides = {}) => ({
  connected: false,
  state: 'disconnected',
  demo: false,
  stale: false,
  sourceLabel: 'P4 未连接',
  node: { id: '', name: '', location: '' },
  temperature: null,
  humidity: null,
  co2_ppm: null,
  tvoc_ppb: null,
  smoke_raw: null,
  door_open: null,
  fan_on: null,
  buzzer_on: null,
  gas_alarm: null,
  smoke_alarm: null,
  temp_alarm: null,
  risk_fused: null,
  risk_load: null,
  risk_sensor: null,
  risk_baseline: null,
  risk_vision: null,
  baseline_ready: false,
  baseline: null,
  scene_id: null,
  scene: '未判断',
  briefing: {
    patrols: null,
    vision_abnormal: null,
    sensor_alarms: null,
    access_granted: null,
    access_denied: null,
    events: [],
  },
  identity_event: {
    boot_id: null,
    seq: 0,
    authorized: false,
    name: '',
    confidence: null,
    age_ms: -1,
  },
  lastUpdated: null,
  ...overrides,
});

export function normalizeBaseUrl(value = '') {
  const raw = value.trim();
  if (!raw) return '';
  const withScheme = /^[a-z][a-z\d+.-]*:\/\//i.test(raw) ? raw : `http://${raw}`;
  let parsed;
  try {
    parsed = new URL(withScheme);
  } catch {
    throw new Error('地址格式不正确，请输入 P4 屏幕显示的 IP');
  }
  if (!['http:', 'https:'].includes(parsed.protocol)) throw new Error('仅支持 http:// 或 https:// 地址');
  if (parsed.username || parsed.password) throw new Error('地址中不能包含账号或密码');
  if (!parsed.hostname) throw new Error('地址中缺少 P4 的 IP 或主机名');
  parsed.pathname = parsed.pathname.replace(/\/+$/, '');
  parsed.search = '';
  parsed.hash = '';
  return parsed.toString().replace(/\/$/, '');
}

const withTimeout = async (url, options = {}, timeoutMs = 3500) => {
  const controller = new AbortController();
  const timer = window.setTimeout(() => controller.abort(), timeoutMs);
  try {
    return await fetch(url, { ...options, signal: controller.signal, cache: 'no-store' });
  } catch (error) {
    if (error.name === 'AbortError') throw new Error('连接超时，请确认手机/电脑与 P4 在同一局域网');
    throw error;
  } finally {
    window.clearTimeout(timer);
  }
};

function assertStatusPayload(payload) {
  if (!payload || typeof payload !== 'object' || Array.isArray(payload)) throw new Error('P4 状态格式无效');
  if (payload.demo === true || payload.mode === 'demo') throw new Error('接口返回演示数据，未接入真实监测视图');
  const required = ['temperature', 'humidity', 'risk_fused'];
  if (!required.some((key) => Object.prototype.hasOwnProperty.call(payload, key)) && !payload.safety) {
    throw new Error('接口已响应，但不是兼容的 P4 状态接口');
  }
}

class P4Gateway {
  constructor() {
    const sameOriginP4 = (isPreviewHost() || isLanGatewayHost()) ? '' : window.location.origin;
    const scannedP4 = new URLSearchParams(window.location.search).get('p4');
    const persistedP4 = window.localStorage.getItem(STORAGE_KEY);
    // Earlier pages accidentally stored the gateway itself as a P4.  Drop
    // that stale value once so existing phones recover without clearing data.
    if (isGatewayUrl(persistedP4)) window.localStorage.removeItem(STORAGE_KEY);
    // The P4 display QR code carries its current LAN address. A scanned URL
    // always wins over stale browser storage, so a student never has to type
    // the P4 address after joining the lab LAN.
    const stored = scannedP4 || (isGatewayUrl(persistedP4) ? '' : persistedP4) || sameOriginP4;
    try {
      this.baseUrl = normalizeBaseUrl(stored);
    } catch {
      this.baseUrl = '';
      window.localStorage.removeItem(STORAGE_KEY);
    }
    this.lastLiveStatus = null;
  }

  getBaseUrl() {
    return this.baseUrl;
  }

  setBaseUrl(value) {
    this.baseUrl = value ? normalizeBaseUrl(value) : '';
    if (this.baseUrl) window.localStorage.setItem(STORAGE_KEY, this.baseUrl);
    else window.localStorage.removeItem(STORAGE_KEY);
  }

  forget() {
    this.setBaseUrl('');
    this.lastLiveStatus = null;
  }

  getShareUrl() {
    if (this.baseUrl) return `${this.baseUrl}/`;
    if (!isPreviewHost()) return `${window.location.origin}/`;
    return '';
  }

  async getStatus() {
    if (!this.baseUrl) return makeUnavailableStatus();
    try {
      const response = await withTimeout(`${this.baseUrl}/api/status`);
      if (!response.ok) throw new Error(`P4 返回 HTTP ${response.status}`);
      const payload = await response.json();
      assertStatusPayload(payload);
      const status = {
        ...makeUnavailableStatus(),
        ...payload,
        connected: true,
        state: 'live',
        demo: false,
        stale: false,
        sourceLabel: 'P4 实时数据',
        lastUpdated: new Date(),
      };
      status.identity_event = {
        ...makeUnavailableStatus().identity_event,
        ...(payload.identity_event && typeof payload.identity_event === 'object' ? payload.identity_event : {}),
      };
      status.node = {
        ...makeUnavailableStatus().node,
        ...(payload.node && typeof payload.node === 'object' ? payload.node : {}),
      };
      this.lastLiveStatus = status;
      return status;
    } catch (error) {
      if (this.lastLiveStatus) {
        return {
          ...this.lastLiveStatus,
          connected: false,
          state: 'stale',
          stale: true,
          sourceLabel: 'P4 连接中断 · 末次数据仅供参考',
          error: error.message,
        };
      }
      const bindingHint = error?.message === 'P4 返回 HTTP 404'
        ? 'P4 已被扫码页面找到，但当前固件没有 /api/status；请烧录包含 Web API 的新固件。'
        : error.message;
      return makeUnavailableStatus({
        state: 'disconnected',
        sourceLabel: 'P4 无法连接',
        error: bindingHint,
      });
    }
  }

  async testConnection(candidate) {
    const base = normalizeBaseUrl(candidate);
    if (!base) throw new Error('请输入 P4 屏幕显示的局域网地址');
    let response;
    try {
      response = await withTimeout(`${base}/api/status`, {}, 4500);
    } catch (error) {
      throw new Error(error.message || '无法连接 P4，请检查地址和局域网');
    }
    if (!response.ok) throw new Error(`P4 返回 HTTP ${response.status}`);
    const payload = await response.json();
    assertStatusPayload(payload);
    this.setBaseUrl(base);
    this.lastLiveStatus = {
      ...makeUnavailableStatus(),
      ...payload,
      connected: true,
      state: 'live',
      demo: false,
      sourceLabel: 'P4 实时数据',
      lastUpdated: new Date(),
    };
    this.lastLiveStatus.identity_event = {
      ...makeUnavailableStatus().identity_event,
      ...(payload.identity_event && typeof payload.identity_event === 'object' ? payload.identity_event : {}),
    };
    this.lastLiveStatus.node = {
      ...makeUnavailableStatus().node,
      ...(payload.node && typeof payload.node === 'object' ? payload.node : {}),
    };
    return this.lastLiveStatus;
  }


  async sendAction(command) {
    if (!this.baseUrl) throw new Error('P4 未连接，不能下发现场命令');
    if (this.lastLiveStatus?.capabilities?.actuation !== true) throw new Error('设备未开放远程联动，命令不会下发');
    const response = await withTimeout(`${this.baseUrl}/api/action?cmd=${encodeURIComponent(command)}`);
    if (!response.ok) throw new Error(`命令返回 HTTP ${response.status}`);
    const result = await response.json();
    if (result.ok === false || result.accepted === false) throw new Error(result.error || result.message || '设备拒绝了命令');
    return { ...result, receipt: 'P4 已接受命令；当前接口没有物理执行回执' };
  }

  async syncExperimentContext(context) {
    if (!this.baseUrl) throw new Error('P4 未连接，实验上下文暂存于当前浏览器');
    const body = JSON.stringify(context);
    if (new TextEncoder().encode(body).byteLength > 2048) {
      throw new Error('实验上下文过长，请精简步骤或测量说明');
    }
    /* text/plain keeps the direct-P4 LAN request a CORS simple request during
     * Vite development. P4 still parses and validates the JSON body itself. */
    const response = await withTimeout(`${this.baseUrl}/api/experiment/context`, {
      method: 'POST',
      headers: { 'Content-Type': 'text/plain;charset=UTF-8' },
      body,
    }, 3500);
    if (!response.ok) throw new Error(`实验上下文同步失败：HTTP ${response.status}`);
    return response.json();
  }
}

export const p4Gateway = new P4Gateway();
