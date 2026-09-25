import assert from 'node:assert/strict';
import test from 'node:test';
import {readAssistantStream} from '../src/assistantStream.js';
const response = chunks => new Response(new ReadableStream({start(controller){for(const chunk of chunks)controller.enqueue(new TextEncoder().encode(chunk));controller.close();}}),{headers:{'content-type':'text/event-stream'}});
test('SSE chunks are parsed incrementally and only done completes',async()=>{
 const updates=[];
 const result=await readAssistantStream(response(['event: meta\ndata: {"request_id":"a"}\n\n','event: del','ta\ndata: {"request_id":"a","text":"先断电"}\n\n','event: done\ndata: {"request_id":"a","answer":"先断电再核查。"}\n\n']), (kind,data,text)=>updates.push({kind,text}));
 assert.equal(updates[1].text,'先断电');assert.equal(result.answer,'先断电再核查。');
});
test('premature EOF never turns partial instructions into completed answer',async()=>{
 await assert.rejects(readAssistantStream(response(['event: delta\ndata: {"request_id":"a","text":"不要"}\n\n'])),/未完成/);
});
test('error event and mixed request ids do not complete',async()=>{
 await assert.rejects(readAssistantStream(response(['event: error\ndata: {"message":"后端失败"}\n\n'])),/后端失败/);
 await assert.rejects(readAssistantStream(response(['event: meta\ndata: {"request_id":"a"}\n\nevent: done\ndata: {"request_id":"b","answer":"旧轮次"}\n\n'])),/轮次不一致/);
});
