/** @param {unknown} value */
const validCount = (value) => typeof value === 'number' && Number.isSafeInteger(value) && value >= 0;

/**
 * List endpoints are bounded. Use the independent full-count fields for totals.
 * @param {{pending_events?: unknown, nodes?: Array<{pending_events?: unknown, active_events_truncated?: boolean}>, events?: Array<{status?: string}>}} data
 */
export function pendingEventSummary(data) {
  const nodes = Array.isArray(data.nodes) ? data.nodes : [];
  const events = Array.isArray(data.events) ? data.events : [];
  const listed = events.filter((event) => event.status !== 'recovered').length;
  let count = listed;
  let exact = false;
  if (validCount(data.pending_events)) {
    count = Number(data.pending_events); exact = true;
  } else if (nodes.length && nodes.every((node) => validCount(node.pending_events))) {
    count = nodes.reduce((total, node) => total + Number(node.pending_events), 0); exact = true;
  } else if (!nodes.length && !events.length) {
    exact = true;
  }
  // Inconsistent snapshots must not hide events already present in the list.
  if (count < listed) { count = listed; exact = false; }
  const truncated = nodes.some((node) => node.active_events_truncated === true) || count > listed || events.length >= 500;
  return { count, exact, truncated, listed, display: exact ? String(count) : `≥${count}` };
}
