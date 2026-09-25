// Parses fetch-based SSE without accepting a partial response as completion.
export async function readAssistantStream(response, onEvent = () => {}) {
  if (!response.body || !response.headers.get('content-type')?.includes('text/event-stream')) throw new Error('网关未返回兼容的流式响应');
  const reader = response.body.getReader();
  const decoder = new TextDecoder();
  let buffer = '';
  let partial = '';
  let requestId = '';
  let result = null;
  const consume = (block) => {
    let kind = 'message';
    const lines = [];
    for (const line of block.split('\n')) {
      if (line.startsWith('event:')) kind = line.slice(6).trim();
      if (line.startsWith('data:')) lines.push(line.slice(5).trimStart());
    }
    if (!lines.length) return;
    const data = JSON.parse(lines.join('\n'));
    if (data.request_id) {
      if (requestId && requestId !== data.request_id) throw new Error('流式回复轮次不一致，已停止接收');
      requestId = data.request_id;
    }
    if (kind === 'delta' && typeof data.text === 'string') partial += data.text;
    if (kind === 'error') {
      const error = new Error(data.message || '回答未完成');
      error.partial = partial; throw error;
    }
    if (kind === 'done') {
      if (typeof data.answer !== 'string' || !data.answer.trim()) throw new Error('回答结束但未返回有效内容');
      result = data;
    }
    onEvent(kind, data, partial);
  };
  try {
    while (!result) {
      const {value, done} = await reader.read();
      buffer += decoder.decode(value || new Uint8Array(), {stream:!done});
      buffer = buffer.replace(/\r\n/g, '\n');
      if (buffer.length > 256000 || partial.length > 128000) throw new Error('回答超过接收上限，已停止');
      let boundary;
      while ((boundary = buffer.indexOf('\n\n')) >= 0) {
        const block = buffer.slice(0,boundary); buffer=buffer.slice(boundary+2); consume(block);
        if (result) break;
      }
      if (done) { if (!result && buffer.trim()) consume(buffer); break; }
    }
    if (!result) { const error = new Error('连接提前结束，回答未完成'); error.partial=partial; throw error; }
    return result;
  } finally { await reader.cancel().catch(()=>{}); reader.releaseLock(); }
}
