import io
import json
import sys
import threading
import unittest
from pathlib import Path
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'gateway'))
from fastapi import FastAPI
from fastapi.testclient import TestClient
import voice_api


def fake_response(*items):
    data = b''.join(json.dumps(i, ensure_ascii=False).encode() + b'\n' for i in items)
    return lambda *args, **kwargs: io.BytesIO(data)


class StreamTests(unittest.TestCase):
    def events(self, *items):
        return list(voice_api._ollama_events({}, threading.Event(), fake_response(*items)))

    def test_real_incremental_then_done(self):
        result = self.events({'message': {'content': '先断电。'}, 'done': False},
                             {'message': {'content': '再检查接线。'}, 'done': True, 'done_reason': 'stop'})
        self.assertEqual([k for k, _ in result], ['delta', 'delta', 'done'])
        self.assertEqual(result[-1][1]['answer'], '先断电。再检查接线。')

    def test_cut_connection_is_not_success(self):
        result = self.events({'message': {'content': '只有一半'}, 'done': False})
        self.assertEqual(result[-1][0], 'error')
        self.assertTrue(result[-1][1]['partial'])
        self.assertNotIn('done', [k for k, _ in result])

    def test_token_limit_is_not_success(self):
        result = self.events({'message': {'content': '截断'}, 'done': True, 'done_reason': 'length'})
        self.assertEqual(result[-1][0], 'error')

    def test_no_tool_json_or_error_body_leak(self):
        for item in [{'message': {'content': '{"spoken_reply":"错误"}'}},
                     {'message': {'tool_calls': [{'name': 'open_door'}]}},
                     {'error': 'SECRET_UPSTREAM_BODY'}]:
            result = self.events(item)
            self.assertEqual(result[0][0], 'error')
            self.assertNotIn('SECRET_UPSTREAM_BODY', repr(result))

    def test_cancel_after_first_chunk_closes_source(self):
        stop = threading.Event()
        response = io.BytesIO(b'{"message":{"content":"first"},"done":false}\n')
        result = voice_api._ollama_events({}, stop, lambda *a, **kw: response)
        self.assertEqual(next(result)[0], 'delta')
        stop.set()
        self.assertEqual(list(result), [])
        self.assertTrue(response.closed)

    def test_pre_cancel_never_opens_socket(self):
        stop = threading.Event(); stop.set()
        def opener(*a, **kw):
            self.fail('cancelled request opened a socket')
        self.assertEqual(list(voice_api._ollama_events({}, stop, opener)), [])

    def test_route_sse_contract(self):
        app = FastAPI()
        app.include_router(voice_api.create_voice_router(lambda q: [
            {'id': 'safe-1', 'topic': '断电检查', 'source': 'teacher', 'card': '先断电。'}]))
        def provider(payload, stop):
            self.assertTrue(payload['stream'])
            self.assertFalse(payload['think'])
            self.assertNotIn('tools', payload)
            yield 'delta', {'text': '先断电。'}
            yield 'done', {'answer': '先断电。', 'first_token_ms': 12, 'total_ms': 20}
        with patch.object(voice_api, '_ollama_events', provider), TestClient(app) as client:
            result = client.post('/api/v1/voice/stream', json={'question': '下一步？'})
            self.assertEqual(result.status_code, 200)
            self.assertIn('text/event-stream', result.headers['content-type'])
            events = [e for e in result.text.split('\n\n') if e]
            self.assertEqual([e.splitlines()[0] for e in events],
                             ['event: meta', 'event: delta', 'event: done'])
            ids = [json.loads(e.splitlines()[1][6:])['request_id'] for e in events]
            self.assertEqual(len(set(ids)), 1)
            self.assertEqual(client.post('/api/v1/voice/stream', json={'question': '   '}).status_code, 422)


if __name__ == '__main__': unittest.main()
