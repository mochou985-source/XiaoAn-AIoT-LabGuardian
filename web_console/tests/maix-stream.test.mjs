import assert from 'node:assert/strict';
import test from 'node:test';
import { normalizeMaixAddress, maixStreamUrl, validateMaixStreamStatus } from '../src/maixStream.js';
test('Maix WiFi video uses a separate explicit address and fixed MJPEG path',()=>{
  assert.equal(normalizeMaixAddress('192.168.1.22'),'http://192.168.1.22:41043');
  assert.equal(normalizeMaixAddress(' http://192.168.1.22:41043/ '),'http://192.168.1.22:41043');
  assert.equal(maixStreamUrl('http://192.168.1.22:41043','http:'),'http://192.168.1.22:41043/stream.mjpg');
  assert.equal(maixStreamUrl('https://video.example.edu','https:'),'https://video.example.edu/stream.mjpg');
});
test('mixed content, credentials, paths, queries and unsafe schemes fail closed',()=>{
  assert.throws(()=>maixStreamUrl('http://192.168.1.22:41043','https:'),/HTTPS/);
  for(const address of ['', 'javascript:alert(1)','ftp://192.168.1.22','http://user:secret@192.168.1.22','http://192.168.1.22/api/face.jpg','http://192.168.1.22/?token=secret','http://192.168.1.22/#x']) assert.throws(()=>normalizeMaixAddress(address));
});

test('registered platform source uses the same fresh-video viewer',()=>{
  const base='http://192.168.1.10:8000/api/v1/video/sources/aaaaaaaaaaaaaaaaaaaaaaaa';
  assert.equal(normalizeMaixAddress(base),base);
  assert.equal(maixStreamUrl(base),base+'/stream.mjpg');
  assert.throws(()=>normalizeMaixAddress(base+'/frame'));
  assert.throws(()=>normalizeMaixAddress(base+'?key=secret'));
});

test('video freshness requires a ready stream and real finite frame age',()=>{
  assert.equal(validateMaixStreamStatus({stream_ready:true,frame_age_ms:3000,frame_seq:4}).frame_seq,4);
  for(const status of [null,{}, {stream_ready:true,frame_age_ms:0}, {stream_ready:false,frame_age_ms:0,frame_seq:1}, {stream_ready:true,frame_age_ms:3001,frame_seq:1}, {stream_ready:true,frame_age_ms:null,frame_seq:1}, {stream_ready:true,frame_age_ms:'0',frame_seq:1}, {stream_ready:true,frame_age_ms:-1,frame_seq:1}, {stream_ready:true,frame_age_ms:Infinity,frame_seq:1}]) assert.throws(()=>validateMaixStreamStatus(status));
});
