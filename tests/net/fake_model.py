"""A stand-in model server for the test suite: answers like Claude (/v1/messages) or OpenAI
(/v1/chat/completions, /v1/embeddings) and logs every request body as one JSON line."""
import json, sys, time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

LOG = sys.argv[2]


class H(BaseHTTPRequestHandler):
    def log_message(self, *a):
        pass

    def reply(self, code, obj):
        b = json.dumps(obj).encode()
        self.send_response(code)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(b)))
        self.end_headers()
        self.wfile.write(b)

    def do_POST(self):
        twice = []                                                 # a key written twice in one object: JSON keeps only one
        def once(pairs):
            twice.extend(k for k in dict(pairs) if sum(k == q for q, _ in pairs) > 1)
            return dict(pairs)
        body = json.loads(self.rfile.read(int(self.headers["Content-Length"])), object_pairs_hook=once)
        with open(LOG, "a") as f:
            f.write(json.dumps({"path": self.path, "version": self.headers.get("anthropic-version"),
                                "key": bool(self.headers.get("x-api-key") or self.headers.get("Authorization")),
                                "google": self.headers.get("Authorization") == "Bearer gem", "subq": self.headers.get("Authorization") == "Bearer sub", "twice": twice, "body": body}) + "\n")
        if "slow me" in json.dumps(body):                      # outlasts a function's timeout clause
            time.sleep(3)
        if body.get("model") == "unknown":                        # a decision model the service no longer knows
            return self.reply(422, {"detail": {"error_type": "validation_error", "message": "Unknown model 'unknown'."}})
        if body.get("model") == "refused":                         # Google's errors come in a list
            return self.reply(400, [{"error": {"code": 400, "message": "Thinking level MINIMAL is not supported"}}])
        if body.get("model") == "broken" or body.get("input") == "fail me":
            return self.reply(500, {"error": {"message": "the model is down"}})
        if self.path.endswith(("/systemone", "/decisions")):     # a decision model (SubQ Snap, Jev)
            state, q = str(body["state"]).lower(), body["questions"]["q"]
            if q["type"] == "noul":
                return self.reply(200, {"model": body["model"], "answers": {"q": {"type": "noul", "noul": 0.8 if "?" in state else 0.1}},
                                        "usage": {"input_tokens": 9, "output_tokens": 0}})
            keys = list(q["criteria"])
            hit = next((k for k in keys if str(q["criteria"][k]).split(":")[0].lower() in state), keys[0])
            probs = {k: (0.9 if k == hit else round(0.1 / (len(keys) - 1), 6)) for k in keys}
            return self.reply(200, {"model": body["model"], "answers": {"q": {"type": "choice", "choice": hit, "probabilities": probs,
                                    "confidence": 0.85}}, "usage": {"input_tokens": 9, "output_tokens": 0}})
        if self.path.endswith("/embeddings"):
            v = [1.0, 0.0, 0.5] if "cat" in body["input"] else [0.0, 1.0, 0.0]
            return self.reply(200, {"data": [{"embedding": v}], "usage": {"prompt_tokens": 3}})
        msgs = body["messages"]
        last = msgs[-1]
        answered = any(m["role"] == "tool" for m in msgs) or any(
            isinstance(m["content"], list) and any(b.get("type") == "tool_result" for b in m["content"]) for m in msgs)
        def last_text():
            c = last["content"]
            if isinstance(c, str):
                return c
            return "".join(b.get("text", "") for b in c if b.get("type") == "text")
        if body.get("stream"):
            text = ("anth:" if self.path.endswith("/messages") else "oai:") + last_text()
            pieces = [text[i:i + 3] for i in range(0, len(text), 3)]
            if self.path.endswith("/messages"):
                ev = [{"type": "message_start", "message": {"usage": {"input_tokens": 4}}}]
                ev += [{"type": "content_block_delta", "index": 0, "delta": {"type": "text_delta", "text": p}} for p in pieces]
                ev += [{"type": "message_delta", "delta": {"stop_reason": "end_turn"}, "usage": {"output_tokens": 6}}, {"type": "message_stop"}]
                out = "".join(f"event: {e['type']}\ndata: {json.dumps(e)}\n\n" for e in ev)
            else:
                ev = [{"choices": [{"delta": {"content": p}}]} for p in pieces] + [{"choices": [], "usage": {"prompt_tokens": 4, "completion_tokens": 6}}]
                out = "".join(f"data: {json.dumps(e)}\r\n\r\n" for e in ev) + "data: [DONE]\r\n\r\n"
            b = out.encode()
            self.send_response(200)
            self.send_header("Content-Type", "text/event-stream")
            self.send_header("Content-Length", str(len(b)))
            self.end_headers()
            self.wfile.write(b)
            return
        want_tool = body.get("tools") and not answered
        want_json = body.get("output_config") or body.get("response_format")
        schema = ((body.get("output_config") or {}).get("format") or {}).get("schema") or \
                 ((body.get("response_format") or {}).get("json_schema") or {}).get("schema") or {}
        labels = schema.get("properties", {}).get("label", {}).get("enum")
        label_json = None
        if labels:                                        # classify through a chat model: one of the labels
            said = last_text().lower()
            pick = next((l for l in labels if l.lower() in said), labels[0])
            label_json = json.dumps({"label": pick, "sure": 0.7})
            if body.get("model") == "prose":               # a model that ignores the schema
                label_json = f"**Label: {pick.lower()}** (confidence 0.8, version 2)"
        if self.path.endswith("/messages"):
            if want_tool:
                content = [{"type": "thinking", "thinking": "", "signature": "sig-1"},
                           {"type": "tool_use", "id": "toolu_1", "name": body["tools"][0]["name"], "input": {"city": "Paris"}},
                           {"type": "tool_use", "id": "toolu_2", "name": body["tools"][0]["name"], "input": {"city": "Rome"}}]
                stop = "tool_use"
            else:
                text = label_json or ('{"name": "Ada", "age": 36}' if want_json else "anth:" + last_text())
                content = [{"type": "thinking", "thinking": "", "signature": "sig-2"}, {"type": "text", "text": text}]
                stop = "end_turn"
            return self.reply(200, {"content": content, "stop_reason": stop, "usage": {"input_tokens": 10, "output_tokens": 5}})
        if want_tool:
            msg = {"role": "assistant", "content": None, "tool_calls": [
                {"id": "call_1", "type": "function", "function": {"name": body["tools"][0]["function"]["name"], "arguments": '{"city": "Paris"}'}}]}
            if body["model"].startswith("gemini"):                 # Google signs its tool calls
                msg["tool_calls"][0]["extra_content"] = {"google": {"thought_signature": "sig/A+b=="}}
            fin = "tool_calls"
        else:
            text = label_json or ('```json\n{"name": "Ada", "age": 36}\n```' if want_json else "oai:" + last_text())
            msg, fin = {"role": "assistant", "content": text}, "stop"
        choice = {"message": msg, "finish_reason": fin}
        if body.get("logprobs") and label_json:            # the label's first token at 61%
            k = text.index('"label": "') + 10
            choice["logprobs"] = {"content": [{"token": text[:k], "logprob": -0.01}, {"token": text[k:k + 2], "logprob": -0.4943},
                                              {"token": text[k + 2:], "logprob": -0.01}]}
        self.reply(200, {"choices": [choice], "usage": {"prompt_tokens": 7, "completion_tokens": 3}})


ThreadingHTTPServer(("127.0.0.1", int(sys.argv[1])), H).serve_forever()
