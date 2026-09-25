export const hasReading = (value) => value !== null && value !== undefined && value !== '' && Number.isFinite(Number(value));
export const qualityLabel = (quality) => ({ valid: '数据有效', partial: '部分缺测', stale: '采样过期', missing: '未收到采样' }[quality] || '质量未验证');
export function safetyVerdict(status) {
  if (!status?.connected || status.stale || status.state !== 'live') return { tone: 'unknown', title: '现场状态待确认', detail: '设备未连接或连接中断，末次读数不能表示当前现场。' };
  if ([status.gas_alarm, status.smoke_alarm, status.temp_alarm].some((flag) => flag === true)) return { tone: 'danger', title: '存在现场告警', detail: '先按实验室规程核查告警来源；其他正常读数不能抵消此告警。' };
  if (status.safety?.status === 'danger') return { tone: 'danger', title: '存在现场告警', detail: '查看来源并进行现场核查；确认收到不代表危险解除。' };
  if (status.safety?.status === 'warning') return { tone: 'warning', title: '需要人工复核', detail: '检查事件与原始证据，不将模型结论直接视为处置结果。' };
  if (status.safety?.sensor_quality !== 'valid') return { tone: 'unknown', title: '设备在线，监测尚不完整', detail: `${qualityLabel(status.safety?.sensor_quality)}。请检查传感节点、预热状态及采样时间。` };
  if (status.safety?.status !== 'normal') return { tone: 'unknown', title: '监测结论待确认', detail: '尚未收到明确的现场状态，不能据此判断正常。' };
  return { tone: 'ok', title: '已上报通道未见告警', detail: '此结论仅覆盖当前有效的监测通道，不代表整个实验室绝对安全。' };
}
export function sensorValue(status, key, unit = '', digits = 1) {
  if (!status?.connected || status.stale || ['missing', 'stale'].includes(status.safety?.sensor_quality) || !hasReading(status[key])) return '—';
  return `${Number(status[key]).toFixed(digits)}${unit ? ` ${unit}` : ''}`;
}
export function canSendPhysicalCommand(status, verifiedTeacher) {
  return Boolean(verifiedTeacher && status?.connected && status.state === 'live' && !status.stale && status.capabilities?.actuation === true);
}
