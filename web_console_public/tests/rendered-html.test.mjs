import assert from "node:assert/strict";
import test from "node:test";

test("default server-rendered console does not claim live or normal hardware", async () => {
  const { default: worker } = await import(new URL("../dist/server/index.js", import.meta.url));
  const response = await worker.fetch(new Request("http://localhost/", {headers:{accept:"text/html"}}), {
    ASSETS: { fetch: async () => new Response("Not found", {status:404}) },
  }, {waitUntil(){},passThroughOnException(){}});
  assert.equal(response.status,200);
  const html = await response.text();
  assert.match(html,/现场状态待确认/);
  assert.match(html,/未获取现场数据/);
  assert.match(html,/MaixCAM Pro/);
  assert.match(html,/确认收到仅记录跟进/);
  assert.doesNotMatch(html,/25\.8|P4 在线|K230/);
  assert.match(html,/跳到主要内容/);
});
