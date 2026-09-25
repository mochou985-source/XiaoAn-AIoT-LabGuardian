import assert from 'node:assert/strict';
import test from 'node:test';
import { pendingEventSummary } from '../lib/pendingStats.js';
test('full pending count is independent from truncated event details', () => {
  const events = Array.from({length:500}, (_,id) => ({id,status:'active'}));
  assert.deepEqual(pendingEventSummary({nodes:[{pending_events:700,active_events_truncated:true},{pending_events:300,active_events_truncated:true}],events}), {count:1000,exact:true,truncated:true,listed:500,display:'1000'});
});
test('top-level full count wins, acknowledgement remains pending', () => {
  const actual=pendingEventSummary({pending_events:501,nodes:[{pending_events:200}],events:[{status:'acknowledged'},{status:'recovered'}]});
  assert.equal(actual.count,501);assert.equal(actual.listed,1);assert.equal(actual.display,'501');assert.equal(actual.truncated,true);
});
test('legacy or incomplete counts show a lower bound, never a false full total', () => {
  assert.equal(pendingEventSummary({nodes:[{pending_events:20},{}],events:[{status:'active'}]}).display,'≥1');
  assert.equal(pendingEventSummary({pending_events:0,events:[{status:'active'}]}).display,'≥1');
  assert.equal(pendingEventSummary({nodes:[],events:[]}).display,'0');
});
