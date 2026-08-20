const trimBase = (value = '') => String(value).trim().replace(/\/+$/, '');

const detailText = (detail, fallback) => {
  if (typeof detail === 'string' && detail.trim()) return detail;
  if (Array.isArray(detail)) {
    const messages = detail.map((item) => {
      if (!item || typeof item !== 'object') return '';
      const field = Array.isArray(item.loc) ? item.loc.filter((part) => part !== 'body').join(' / ') : '';
      return field ? `${field}：${item.msg || '输入不符合要求'}` : (item.msg || '输入不符合要求');
    }).filter(Boolean);
    if (messages.length) return messages.join('；');
  }
  if (detail && typeof detail === 'object') {
    return detail.message || detail.msg || fallback;
  }
  return fallback;
};

const responseJson = async (response) => {
  const payload = await response.json().catch(() => ({}));
  if (!response.ok) throw new Error(detailText(payload.detail, `网关返回 HTTP ${response.status}`));
  return payload;
};

const request = async (baseUrl, path, options = {}) => {
  const base = trimBase(baseUrl);
  if (!base) throw new Error('局域网网关未连接，账号服务不可用');
  const response = await fetch(`${base}${path}`, {
    cache: 'no-store',
    ...options,
    // Options may add Authorization.  Merge rather than replace the JSON
    // content type, otherwise FastAPI treats the body as a plain string.
    headers: { 'Content-Type': 'application/json', ...(options.headers || {}) },
  });
  return responseJson(response);
};

export const listGatewayAccounts = (baseUrl, nodeId = '', token = '') => request(
  baseUrl,
  `/api/v1/accounts${nodeId ? `?node_id=${encodeURIComponent(nodeId)}` : ''}`,
  { headers: token ? { Authorization: `Bearer ${token}` } : {} },
);

export const getGatewayAuthStatus = (baseUrl) => request(baseUrl, '/api/v1/auth/status');

export const createGatewayAccount = (baseUrl, draft, token = '') => request(baseUrl, '/api/v1/accounts', {
  method: 'POST', body: JSON.stringify(draft), headers: token ? { Authorization: `Bearer ${token}` } : {},
});

export const loginGatewayAccount = (baseUrl, account, pin, nodeId = '') => request(baseUrl, '/api/v1/accounts/login', {
  method: 'POST', body: JSON.stringify({ account, pin, node_id: nodeId }),
});

export const getGatewayCurrentAccount = (baseUrl, token) => request(baseUrl, '/api/v1/accounts/me', {
  headers: token ? { Authorization: `Bearer ${token}` } : {},
});

export const setGatewayAccountEnabled = (baseUrl, accountId, enabled, token) => request(
  baseUrl,
  `/api/v1/accounts/${encodeURIComponent(accountId)}/enabled`,
  { method: 'POST', body: JSON.stringify({ enabled }), headers: token ? { Authorization: `Bearer ${token}` } : {} },
);
