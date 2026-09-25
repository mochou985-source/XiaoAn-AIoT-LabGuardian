import assert from 'node:assert/strict';
import test from 'node:test';
import { safetyVerdict, sensorValue, canSendPhysicalCommand } from '../src/safetyModel.js';
const connected = {connected:true,state:'live',stale:false};
test('missing values and connected P4 alone never imply safe sensors',()=>{
  assert.equal(safetyVerdict({...connected,risk_fused:null}).tone,'unknown');
  assert.equal(sensorValue({...connected,temperature:25,safety:{sensor_quality:'missing'}},'temperature'),'—');
  assert.equal(sensorValue({...connected,temperature:null,safety:{sensor_quality:'valid'}},'temperature'),'—');
});
test('hard alarm is not cancelled by normal fused or unrelated data',()=>{
  assert.equal(safetyVerdict({...connected,risk_fused:0,temp_alarm:true,safety:{status:'normal',sensor_quality:'valid'}}).tone,'danger');
});
test('stale readings and control capabilities fail closed',()=>{
  assert.equal(safetyVerdict({...connected,stale:true,safety:{status:'normal',sensor_quality:'valid'}}).tone,'unknown');
  assert.equal(canSendPhysicalCommand({...connected},true),false);
  assert.equal(canSendPhysicalCommand({...connected,capabilities:{actuation:true}},false),false);
  assert.equal(canSendPhysicalCommand({...connected,capabilities:{actuation:true},stale:true},true),false);
  assert.equal(canSendPhysicalCommand({...connected,capabilities:{actuation:true}},true),true);
});
