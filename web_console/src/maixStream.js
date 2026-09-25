/** WiFi viewer address is independent from the P4 evidence/identity endpoints. */
export function normalizeMaixAddress(value) {
  const raw = String(value || '').trim();
  if (!raw) throw new Error('先填写 MaixCAM Pro 的 WiFi 地址');
  const explicitScheme = /^[a-z][a-z\d+.-]*:\/\//i.test(raw);
  let url;
  try { url = new URL(explicitScheme ? raw : `http://${raw}`); }
  catch { throw new Error('地址无效，请填写 Maix WiFi IP 和端口，例如 192.168.1.22:41043'); }
  if (!['http:', 'https:'].includes(url.protocol)) throw new Error('视频地址只支持 http:// 或 https://');
  if (url.username || url.password) throw new Error('视频地址不能包含账号或密码');
  if (url.search || url.hash || !['', '/'].includes(url.pathname) && !/^\/api\/v1\/video\/sources\/[a-f0-9]{24}$/.test(url.pathname)) throw new Error('仅填写服务地址，不包含路径、查询参数或锚点');
  if (!explicitScheme && !url.port) url.port = '41043';
  return url.origin + (url.pathname === '/' ? '' : url.pathname);
}

export function maixStreamUrl(address, pageProtocol = 'http:') {
  const base = normalizeMaixAddress(address);
  if (pageProtocol === 'https:' && new URL(base).protocol === 'http:') {
    throw new Error('当前页面使用 HTTPS，浏览器会阻止 HTTP 视频。请在同一局域网的 HTTP 工作台预览，或配置 HTTPS 网关反向代理。');
  }
  return `${base}/stream.mjpg`;
}

export function validateMaixStreamStatus(status) {
  if (!status || status.stream_ready !== true || typeof status.frame_age_ms !== 'number' || !Number.isFinite(status.frame_age_ms) || status.frame_age_ms < 0 || status.frame_age_ms > 3000 || !Number.isInteger(status.frame_seq) || status.frame_seq < 0) {
    throw new Error('Maix 没有有效的新画面，视频已停止。请检查相机与 WiFi 服务后重试。');
  }
  return status;
}
