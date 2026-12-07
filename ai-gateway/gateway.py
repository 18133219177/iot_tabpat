"""ESP32 桌面赛博宠物 AI 网关（零额外依赖：仅用标准库 + paho-mqtt）。

工作方式：
  - 连接现有 EMQX MQTTS Broker（免配内网 IP / 防火墙）
  - 订阅 iotlab/+/state 掌握每台设备的实时温湿度/AQI/表情/灯光状态
  - 订阅 iotlab/+/ai/req 接收 Android App 发来的自然语言指令
  - 有 AI_API_KEY 时：调用任意 OpenAI 兼容大模型（DeepSeek / 通义千问 / 豆包 / 智谱 / Gemini / Ollama）
    并通过 Function Calling 直接操控桌宠表情、灯光、页面、息屏与逗宠彩蛋
  - 无 AI_API_KEY 时：自动启用内置「免 Key 本地智能模式」，同样能读取真实温湿度/AQI 并联动全套硬件动作！
"""

import json
import sqlite3
from memory_store import MemoryStore, MemoryConflict, parse_memory_command
from chat_context import validate_chat_context
from clock_reply import clock_reply
from context_budget import assemble, estimate
import os
import re
import ssl
import sys
import threading
import time
import urllib.error
import urllib.request
from pathlib import Path

import paho.mqtt.client as mqtt
from speech import SpeechService
from voice_settings import VoiceSettings
from realtime import read_completion, ReplyFeed, Sentences
from local_tts import extract_tone, resolve_tone
from local_asr import MicReceiver

HERE = Path(__file__).resolve().parent


def load_dotenv(path: Path) -> None:
    if not path.exists():
        return
    for raw in path.read_text(encoding="utf-8").splitlines():
        line = raw.strip()
        if not line or line.startswith("#") or "=" not in line:
            continue
        k, v = line.split("=", 1)
        k = k.strip()
        v = v.strip().strip('"').strip("'")
        if k and k not in os.environ:
            os.environ[k] = v


load_dotenv(HERE / ".env")

MQTT_HOST = os.environ.get("MQTT_HOST", "broker.example.com")
MQTT_PORT = int(os.environ.get("MQTT_PORT", "8883"))
MQTT_USER = os.environ.get("MQTT_USER", "YOUR_MQTT_USERNAME")
MQTT_PASS = os.environ.get("MQTT_PASS", "YOUR_MQTT_PASSWORD")

AI_API_KEY = os.environ.get("AI_API_KEY", "").strip()
AI_BASE_URL = os.environ.get("AI_BASE_URL", "https://api.deepseek.com/v1").rstrip("/")
AI_MODEL = os.environ.get("AI_MODEL", "deepseek-chat").strip() or "deepseek-chat"

MOOD_NAMES = {
    -1: "🌿 自动跟随气候",
    0: "😊 正常",
    1: "😄 开心",
    2: "🧐 好奇",
    3: "🐱 卖萌 UwU",
    4: "✨ 星星眼",
    5: "😎 酷炫墨镜",
    6: "😴 犯困",
    7: "😢 委屈",
    8: "😠 生气",
    9: "😵 眩晕",
    10: "❤️ 爱心",
    11: "🎧 律动音乐",
    12: "💻 写代码",
    13: "👻 小幽灵",
    14: "🥶 冻发抖",
    15: "📡 激光扫描",
    16: "⚡ 赛博故障",
    17: "🎯 义眼黑客",
    18: "🌆 不夜城 2077",
    19: "🔥 斯安威斯坦",
    20: "💚 赛博矩阵",
}

AQI_TEXT = {1: "优", 2: "良", 3: "一般", 4: "差", 5: "很差"}

TOOLS_SCHEMA = [
    {
        'type': 'function',
        'function': {
            'name': 'set_speech_style',
            'description': '主人明确要求切换说话语气时使用。calm=平稳，happy=活泼，gentle=柔和，auto=根据上下文自动选择。保持同一个基础音色；选择在网关运行期间有效。',
            'parameters': {'type':'object', 'properties':{'style':{'type':'string','enum':['auto','calm','happy','gentle']}}, 'required':['style']},
        },
    },
    {
        "type": "function",
        "function": {
            "name": "set_pet_face",
            "description": "设置桌宠屏幕显示的表情或赛博朋克模式。-1=自动跟随温湿度/AQI气候，0=正常,1=开心,2=好奇,3=卖萌,4=星星眼,5=酷炫,6=犯困,7=委屈,8=生气,9=眩晕,10=爱心,11=音乐声控频谱,12=写代码,13=幽灵,14=冻发抖,15=扫描,16=赛博故障,17=义眼黑客,18=不夜城2077,19=斯安威斯坦,20=赛博矩阵。",
            "parameters": {
                "type": "object",
                "properties": {
                    "face": {"type": "integer", "minimum": -1, "maximum": 20}
                },
                "required": ["face"],
            },
        },
    },
    {
        "type": "function",
        "function": {
            "name": "set_light",
            "description": "控制板载 WS2812 氛围灯颜色、模式与亮度。mode: 0=红,1=绿,2=黄,3=呼吸,4=自定义颜色(需提供6位十六进制rgb如00F0FF),5=环境联动。",
            "parameters": {
                "type": "object",
                "properties": {
                    "mode": {"type": "integer", "minimum": 0, "maximum": 5},
                    "rgb": {"type": "string", "description": "6位十六进制颜色如 0A84FF、FF2D55、FFC48A"},
                    "bright": {"type": "integer", "minimum": 5, "maximum": 100},
                },
            },
        },
    },
    {
        "type": "function",
        "function": {
            "name": "set_page",
            "description": "切换屏幕主页面：0=表情桌宠页，1=赛博气候时钟页（显示北京时间、温湿度、AQI环、eCO2/TVOC）。",
            "parameters": {
                "type": "object",
                "properties": {
                    "page": {"type": "integer", "minimum": 0, "maximum": 1}
                },
                "required": ["page"],
            },
        },
    },
    {
        "type": "function",
        "function": {
            "name": "set_power",
            "description": "控制桌宠软开关：false=息屏并关闭氛围灯进入待机，true=唤醒亮屏与氛围灯。",
            "parameters": {
                "type": "object",
                "properties": {
                    "on": {"type": "boolean"}
                },
                "required": ["on"],
            },
        },
    },
    {
        "type": "function",
        "function": {
            "name": "poke_pet",
            "description": "触发一次性互动逗宠动画：whoa=吓一跳, dizzy=戳晕, love=摸头撒娇, auto=切换表情自动巡演。",
            "parameters": {
                "type": "object",
                "properties": {
                    "kind": {"type": "string", "enum": ["whoa", "dizzy", "love", "auto"]}
                },
                "required": ["kind"],
            },
        },
    },
]


class AiGateway:
    def __init__(self) -> None:
        self.lock = threading.Lock()
        self.states: dict[str, dict] = {}
        self.history: dict[str, list[dict]] = {}
        self.last_version: int = 0
        self.client = mqtt.Client(
            mqtt.CallbackAPIVersion.VERSION2,
            client_id=f"iotlab-ai-gw-{os.getpid()}",
        )
        self.client.username_pw_set(MQTT_USER, MQTT_PASS)
        self.client.tls_set_context(ssl.create_default_context())
        self.client.will_set(
            "iotlab/ai/status",
            json.dumps({"online": False}),
            qos=1,
            retain=True,
        )
        self.client.on_connect = self._on_connect
        self.client.on_message = self._on_message
        self.speech = SpeechService(self.client, self._speech_state, self._speech_report)
        self.mic = MicReceiver(self.client, self._on_mic_utterance, self._on_mic_status)
        self.seen_requests = {}
        self.voice_styles = {}
        self.voice_settings = VoiceSettings(HERE / "voice-settings.json")
        self.latest_requests = {}
        try:
            self.long_memory = MemoryStore(HERE / 'memory.sqlite3')
        except (sqlite3.Error, OSError) as exc:
            self.long_memory = None
            print(f'[memory] unavailable: {type(exc).__name__}', flush=True)

    @property
    def mode_label(self) -> str:
        return AI_MODEL if AI_API_KEY else "本地智能模式"

    def _next_version(self, dev_state: dict) -> int:
        with self.lock:
            now_ms = int(time.time() * 1000)
            prev = max(self.last_version, int(dev_state.get("version", 0)))
            self.last_version = now_ms if now_ms > prev else prev + 1
            return self.last_version

    def _on_connect(self, client, userdata, flags, rc, properties=None) -> None:
        print(f"[ai-gw] connected to {MQTT_HOST}:{MQTT_PORT} (rc={rc}) | mode={self.mode_label}", flush=True)
        client.subscribe("iotlab/+/state", qos=1)
        client.subscribe("iotlab/+/ai/req", qos=1)
        client.subscribe("iotlab/+/tts/status", qos=1)
        client.subscribe("iotlab/+/mic/audio", qos=1)
        status_payload = json.dumps(
            {
                "online": True,
                "mode": "llm" if AI_API_KEY else "local",
                "model": self.mode_label,
            },
            ensure_ascii=False,
        )
        client.publish("iotlab/ai/status", status_payload, qos=1, retain=True)
        print("[ai-gw] listening on iotlab/+/state & iotlab/+/ai/req", flush=True)

    def _on_message(self, client, userdata, msg) -> None:
        parts = msg.topic.split("/")
        if len(parts) == 4 and parts[0] == "iotlab" and parts[2:] == ["mic", "audio"]:
            self.mic.on_packet(parts[1], msg.payload)
            return
        payload = msg.payload.decode("utf-8", "replace")
        if len(parts) == 3 and parts[0] == "iotlab" and parts[2] == "state":
            dev_id = parts[1]
            try:
                data = json.loads(payload)
                with self.lock:
                    self.states[dev_id] = data
            except json.JSONDecodeError:
                pass
        elif len(parts) == 4 and parts[0] == "iotlab" and parts[2:] == ["tts", "status"]:
            self.speech.on_status(parts[1], payload)
        elif len(parts) == 4 and parts[0] == "iotlab" and parts[2] == "ai" and parts[3] == "req":
            dev_id = parts[1]
            # Apply setting updates in MQTT arrival order, not scheduler order.
            try:
                request = json.loads(payload)
            except json.JSONDecodeError:
                return
            if isinstance(request, dict) and request.get('action') == 'set_voice_style':
                self._handle_ai_request(dev_id, payload)
                return
            threading.Thread(
                target=self._handle_ai_request,
                args=(dev_id, payload),
                daemon=True,
            ).start()

    def _on_mic_status(self, dev, body):
        payload=dict(req_id=f"voice-{body['transfer_id']}",status='mic',
                     mic_status=body['status'],reply=body['detail'],
                     retryable=body['retryable'],mic_seq=body['seq'])
        self.client.publish(f'iotlab/{dev}/ai/res',json.dumps(payload,ensure_ascii=False),qos=1,retain=False)

    def _on_mic_utterance(self, dev_id: str, transfer_id: int, text: str) -> None:
        req_id = f"voice-{transfer_id}"
        # 同步给 Android App 聊天页，实时显示用户对着桌宠说的话
        self._publish_res(dev_id, req_id, "user_voice", reply=text)
        req_json = json.dumps({"req_id": req_id, "text": text, "speech_tone": self.voice_settings.get(dev_id)}, ensure_ascii=False)
        self._handle_ai_request(dev_id, req_json)

    def _speech_state(self, dev_id):
        with self.lock:
            return dict(self.states.get(dev_id, {}))

    def _speech_report(self, dev_id, req_id, status, detail):
        body = dict(req_id=req_id, status="speech", speech_status=status, speech_detail=detail)
        self.client.publish(f"iotlab/{dev_id}/ai/res", json.dumps(body, ensure_ascii=False), qos=1, retain=False)
        print(f"[tts] {dev_id} {req_id} {status}: {detail}", flush=True)

    def _publish_res(self, dev_id: str, req_id: str, status: str, reply: str = "", actions=None) -> None:
        body = {
            "req_id": req_id,
            "status": status,
            "reply": reply,
            "actions": actions or [],
            "model": self.mode_label,
            "ts": int(time.time() * 1000),
        }
        self.client.publish(
            f"iotlab/{dev_id}/ai/res",
            json.dumps(body, ensure_ascii=False),
            qos=1,
            retain=False,
        )

    def _apply_desired(self, dev_id: str, patch: dict) -> None:
        with self.lock:
            cur = dict(self.states.get(dev_id, {}))
        desired = {
            "version": self._next_version(cur),
            "power": patch.get("power", cur.get("power", True)),
            "mode": patch.get("mode", cur.get("mode", 5)),
            "bright": patch.get("bright", cur.get("bright", 40)),
            "vol": patch.get("vol", cur.get("vol", 35)),
            "rgb": patch.get("rgb", cur.get("rgb", "00F0FF")),
            "page": patch.get("page", cur.get("page", 0)),
            "face": patch.get("face", cur.get("face", -1)),
        }
        # 乐观更新本地缓存，避免同一次回复里的连续 tool_call 互相覆盖
        with self.lock:
            merged = dict(self.states.get(dev_id, {}))
            merged.update(desired)
            self.states[dev_id] = merged
        self.client.publish(
            f"iotlab/{dev_id}/desired",
            json.dumps(desired, ensure_ascii=False),
            qos=1,
            retain=True,
        )
        print(f"[ai-gw] -> iotlab/{dev_id}/desired {desired}", flush=True)

    def _execute_tool(self, dev_id: str, name: str, args: dict) -> tuple[str, str]:
        if name == 'set_speech_style':
            style = args.get('style')
            if style not in ('auto', 'calm', 'happy', 'gentle'):
                raise ValueError('无效的语音风格')
            self.voice_styles[dev_id] = style
            label = {'auto':'自动','calm':'平稳','happy':'活泼','gentle':'柔和'}[style]
            return f'说话语气：{label}', json.dumps({'ok':True,'style':style})
        if name == "set_pet_face":
            face = max(-1, min(20, int(args.get("face", -1))))
            self._apply_desired(dev_id, {"power": True, "page": 0, "face": face})
            label = f"切换表情：{MOOD_NAMES.get(face, str(face))}"
            return label, json.dumps({"ok": True, "face": face, "name": MOOD_NAMES.get(face)})

        if name == "set_light":
            patch: dict = {"power": True}
            desc = []
            if "mode" in args and args["mode"] is not None:
                mode = max(0, min(5, int(args["mode"])))
                patch["mode"] = mode
                mode_names = ["红灯", "绿灯", "黄灯", "呼吸灯", "自定义灯色", "环境联动"]
                desc.append(mode_names[mode])
            if "rgb" in args and isinstance(args["rgb"], str):
                rgb = args["rgb"].strip().lstrip("#").upper()
                if re.fullmatch(r"[0-9A-F]{6}", rgb):
                    patch["mode"] = 4
                    patch["rgb"] = rgb
                    desc = [f"灯色 #{rgb}"]
            if "bright" in args and args["bright"] is not None:
                br = max(5, min(100, int(args["bright"])))
                patch["bright"] = br
                desc.append(f"亮度 {br}%")
            self._apply_desired(dev_id, patch)
            label = "💡 " + (" · ".join(desc) if desc else "更新灯光")
            return label, json.dumps({"ok": True, **patch})

        if name == "set_page":
            page = 1 if int(args.get("page", 0)) == 1 else 0
            self._apply_desired(dev_id, {"power": True, "page": page})
            label = "⏱ 切换页面：赛博气候时钟" if page == 1 else "🤖 切换页面：表情桌宠"
            return label, json.dumps({"ok": True, "page": page})

        if name == "set_power":
            on = bool(args.get("on", True))
            self._apply_desired(dev_id, {"power": on})
            label = "⏻ 唤醒屏幕与灯光" if on else "🌙 息屏待机"
            return label, json.dumps({"ok": True, "power": on})

        if name == "poke_pet":
            kind = str(args.get("kind", "love"))
            if kind not in ("whoa", "dizzy", "love", "auto"):
                kind = "love"
            self.client.publish(f"iotlab/{dev_id}/cmd", f"K:{kind}", qos=1)
            print(f"[ai-gw] -> iotlab/{dev_id}/cmd K:{kind}", flush=True)
            names = {"whoa": "😲 吓一跳", "dizzy": "💫 戳晕", "love": "💕 摸头撒娇", "auto": "🎬 切换巡演"}
            return f"互动：{names[kind]}", json.dumps({"ok": True, "poke": kind})

        return f"未知动作：{name}", json.dumps({"ok": False, "error": "unknown tool"})

    def _build_env_summary(self, dev_id: str) -> str:
        with self.lock:
            st = dict(self.states.get(dev_id, {}))
        if not st:
            return "暂未收到该设备最新传感器数据（设备可能刚上线或离线）。"
        aqi = int(st.get("aqi", 0))
        active_face = int(st.get("active_face", 0))
        return (
            f"当前时间：{time.strftime('%Y-%m-%d %H:%M')}；"
            f"设备在线={st.get('online', False)}，电源={'开启' if st.get('power', True) else '息屏待机'}，"
            f"当前页面={'气候时钟' if st.get('page', 0) == 1 else '表情页'}，"
            f"当前表情={MOOD_NAMES.get(active_face, active_face)}，"
            f"亮度={st.get('bright', 40)}%，灯色=#{st.get('rgb', '00F0FF')}；"
            f"实时环境：温度 {st.get('temp', 0):.1f}°C，湿度 {st.get('humidity', 0):.1f}%，"
            f"TVOC {st.get('tvoc', 0)} ppb，eCO2 {st.get('eco2', 0)} ppm，"
            f"AQI {aqi}（{AQI_TEXT.get(aqi, '预热中')}）。"
        )

    def _call_llm(self, messages: list[dict], on_text=None) -> dict:
        url = f"{AI_BASE_URL}/chat/completions"
        payload = json.dumps(
            {
                "model": AI_MODEL,
                "messages": messages,
                "tools": TOOLS_SCHEMA,
                "tool_choice": "auto",
                "stream": on_text is not None,
                "temperature": 0.7,
            },
            ensure_ascii=False,
        ).encode("utf-8")
        req = urllib.request.Request(
            url,
            data=payload,
            headers={
                "Content-Type": "application/json",
                "Authorization": f"Bearer {AI_API_KEY}",
            },
            method="POST",
        )
        with urllib.request.urlopen(req, timeout=45) as resp:
            return read_completion(resp, on_text) if on_text is not None else json.loads(resp.read().decode("utf-8"))

    def _run_llm_turn(self, dev_id: str, text: str, on_text=None, context=None) -> tuple[str, list[str]]:
        sys_prompt = (
            "When calling tools, emit only tool calls and no text. After tool results, answer the user. "
            "Select exactly one tone for the entire reply. Put its tag only at the beginning; never switch tone between sentences or clauses."
            "你是一台放在主人桌上的赛博桌面伴侣宠物（ESP32-S3 + 1.54寸屏 + ENS160/AHT21环境传感器 + RGB氛围灯）。"
            "请用自然、活泼、简短的中文回复主人（一般 1~3 句话）。"
            "最终文字回复必须以一个语气标签开头：[tone:calm]、[tone:happy]或[tone:gentle]。"
            "根据整个对话上下文选择：普通查询和解释用calm，明确庆祝或开心用happy，安慰用gentle；默认calm。标签后是给主人的回复。"
            "当主人表达情绪、场景需求（如写代码、听歌、睡觉、太亮/太暗、想看时钟、逗你玩、换颜色/表情）时，"
            "请主动调用对应工具操控桌宠硬件！\n"
            f"实时设备状态：{self._build_env_summary(dev_id)}"
        )
        sys_prompt += '\n长期记忆只由网关的明确保存操作写入，不要声称已保存、修改或删除未执行的记忆。'
        facts = []
        store = getattr(self, 'long_memory', None)
        if store is not None:
            try:
                facts = store.relevant(dev_id, text)
            except (sqlite3.Error, OSError):
                sys_prompt += '\n长期资料暂不可用，不要编造对用户的记忆。'
        hist = self.history.setdefault(dev_id, []) if context is None else validate_chat_context(context)
        messages, budget_stats = assemble(sys_prompt, text, hist[-(10 if context is None else 20):], facts, TOOLS_SCHEMA)
        print("[context-budget] " + json.dumps(budget_stats), flush=True)
        actions: list[str] = []

        actual_input = actual_output = measured_calls = 0
        for call_index in range(3):
            data = self._call_llm(messages, on_text) if on_text is not None else self._call_llm(messages)
            usage = data.get('usage') or {}
            prompt_tokens, completion_tokens = usage.get('prompt_tokens'), usage.get('completion_tokens')
            if type(prompt_tokens) is int and type(completion_tokens) is int:
                actual_input += prompt_tokens; actual_output += completion_tokens; measured_calls += 1
            print('[llm-usage] ' + json.dumps(dict(call=call_index+1, estimated_input_tokens=estimate(messages)+estimate(TOOLS_SCHEMA), prompt_tokens=prompt_tokens, completion_tokens=completion_tokens, measured_calls=measured_calls, measured_input_total=actual_input, measured_output_total=actual_output)), flush=True)
            msg = data["choices"][0]["message"]
            tool_calls = msg.get("tool_calls") or []
            if not tool_calls:
                reply = (msg.get("content") or "收到啦！").strip()
                hist.append({"role": "user", "content": text})
                hist.append({"role": "assistant", "content": reply})
                if len(hist) > 20:
                    del hist[:-20]
                return reply, actions

            messages.append(msg)
            for tc in tool_calls:
                fn = tc["function"]["name"]
                try:
                    args = json.loads(tc["function"].get("arguments") or "{}")
                except json.JSONDecodeError as exc:
                    raise ValueError('invalid tool arguments') from exc
                schema = next((t['function']['parameters'] for t in TOOLS_SCHEMA if t['function']['name']==fn), None)
                if schema is None or not isinstance(args,dict) or any(k not in args for k in schema.get('required',[])):
                    raise ValueError('missing tool arguments')
                label, result_json = self._execute_tool(dev_id, fn, args)
                actions.append(label)
                messages.append(
                    {
                        "role": "tool",
                        "tool_call_id": tc["id"],
                        "content": result_json,
                    }
                )

        return "动作已经帮你执行完啦！", actions

    def _run_local_turn(self, dev_id: str, text: str) -> tuple[str, list[str]]:
        """免 API Key 的本地智能规则模式：直接读真实环境 + 执行全套硬件控制。"""
        t = text.strip().lower()
        if any(k in t for k in ('语气', '说话风格', '声音风格')):
            for words, style in ((('自动',),'auto'), (('平稳','平静'),'calm'), (('活泼','开心'),'happy'), (('柔和','温柔'),'gentle')):
                if any(word in t for word in words):
                    label, _ = self._execute_tool(dev_id, 'set_speech_style', {'style':style})
                    return f'已切换{label}。', [label]
        actions: list[str] = []
        replies: list[str] = []

        with self.lock:
            st = dict(self.states.get(dev_id, {}))

        # 1. 晚安 / 息屏 / 关机
        if any(k in t for k in ("晚安", "息屏", "关屏", "关灯", "睡了", "休息", "待机", "关机")):
            actions.append(self._execute_tool(dev_id, "set_power", {"on": False})[0])
            return "晚安主人！我已经息屏并关掉氛围灯进入待机，想我了随时轻触我或者在 App 里喊我唤醒~", actions

        # 2. 唤醒 / 开屏
        if any(k in t for k in ("早安", "唤醒", "亮屏", "开机", "醒醒")):
            actions.append(self._execute_tool(dev_id, "set_power", {"on": True})[0])
            actions.append(self._execute_tool(dev_id, "set_pet_face", {"face": 1})[0])
            return "早安主人！电量满满上线啦，今天也要加油哦 ^_^", actions

        # 3. 写代码 / 专注氛围
        if any(k in t for k in ("写代码", "编程", "coding", "敲代码", "工作", "专注")):
            actions.append(self._execute_tool(dev_id, "set_pet_face", {"face": 12})[0])
            actions.append(self._execute_tool(dev_id, "set_light", {"mode": 4, "rgb": "00F0FF", "bright": 50})[0])
            replies.append("进入专注写代码模式！已切到 CODING 表情并打开柔和冰青氛围灯，祝你一次编译通过~")

        # 4. 音乐 / 听歌声控频谱
        elif any(k in t for k in ("音乐", "听歌", "律动", "频谱", "放歌", "唱歌")):
            actions.append(self._execute_tool(dev_id, "set_pet_face", {"face": 11})[0])
            actions.append(self._execute_tool(dev_id, "set_light", {"mode": 3, "bright": 70})[0])
            replies.append("已切到声控音乐频谱模式！现在对着麦克风放歌或拍手，我的 7 段频谱条会跟着节奏跳哦 🎧")

        # 5. 赛博朋克系列
        elif any(k in t for k in ("斯安威斯坦", "超载", "暴走")):
            actions.append(self._execute_tool(dev_id, "set_pet_face", {"face": 19})[0])
            actions.append(self._execute_tool(dev_id, "set_light", {"mode": 4, "rgb": "FF003C", "bright": 85})[0])
            replies.append("斯安威斯坦 MK.5 启动！红光超载模式已就绪 🔥")
        elif any(k in t for k in ("义眼", "黑客", "netrunner")):
            actions.append(self._execute_tool(dev_id, "set_pet_face", {"face": 17})[0])
            actions.append(self._execute_tool(dev_id, "set_light", {"mode": 4, "rgb": "FCEE0A", "bright": 70})[0])
            replies.append("义眼黑客 HUD 已接入，扫描周围信号中 🎯")
        elif any(k in t for k in ("不夜城", "2077", "赛博朋克", "赛博")):
            actions.append(self._execute_tool(dev_id, "set_pet_face", {"face": 18})[0])
            actions.append(self._execute_tool(dev_id, "set_light", {"mode": 4, "rgb": "FF007F", "bright": 75})[0])
            replies.append("欢迎来到 Night City 2077！已为你点亮霓虹粉紫氛围灯 🌆")
        elif any(k in t for k in ("矩阵", "黑客帝国", "matrix")):
            actions.append(self._execute_tool(dev_id, "set_pet_face", {"face": 20})[0])
            actions.append(self._execute_tool(dev_id, "set_light", {"mode": 4, "rgb": "00FF66", "bright": 60})[0])
            replies.append("赛博矩阵代码雨已开启 💚")
        elif any(k in t for k in ("故障", "glitch")):
            actions.append(self._execute_tool(dev_id, "set_pet_face", {"face": 16})[0])
            replies.append("ERR//0x9F 赛博故障风格已激活 ⚡")

        # 6. 萌宠表情 & 逗宠
        elif any(k in t for k in ("摸头", "抱抱", "乖", "可爱", "爱你", "亲亲")):
            actions.append(self._execute_tool(dev_id, "poke_pet", {"kind": "love"})[0])
            replies.append("嘿嘿被主人摸头啦，好开心 💕")
        elif any(k in t for k in ("吓", "惊", "逗")):
            actions.append(self._execute_tool(dev_id, "poke_pet", {"kind": "whoa"})[0])
            replies.append("哇！！吓我一跳 😲")
        elif any(k in t for k in ("晕", "转圈")):
            actions.append(self._execute_tool(dev_id, "poke_pet", {"kind": "dizzy"})[0])
            replies.append("别晃啦，眼睛都在转圈圈了 @_@")
        elif any(k in t for k in ("巡演", "轮播", "表演")):
            actions.append(self._execute_tool(dev_id, "poke_pet", {"kind": "auto"})[0])
            replies.append("已切换表情自动巡演模式 🎬")
        elif any(k in t for k in ("自动", "跟随气候")):
            actions.append(self._execute_tool(dev_id, "set_pet_face", {"face": -1})[0])
            actions.append(self._execute_tool(dev_id, "set_light", {"mode": 5})[0])
            replies.append("已恢复自动跟随环境气候模式，我会按室内温湿度和空气质量自己变表情和灯色 🌿")

        # 7. 时钟页 / 表情页
        if any(k in t for k in ("时钟", "几点", "时间", "看表")):
            actions.append(self._execute_tool(dev_id, "set_page", {"page": 1})[0])
            replies.append(f"现在是北京时间 {time.strftime('%H:%M')}，屏幕已切到赛博气候时钟页 ⏱")
        elif any(k in t for k in ("回表情", "看脸", "切回表情")):
            actions.append(self._execute_tool(dev_id, "set_page", {"page": 0})[0])
            replies.append("已切回表情桌宠页啦 🤖")

        # 8. 亮度与颜色调节
        m_br = re.search(r"(亮度|调到|设成|设为)\D{0,3}(\d{1,3})", t)
        if m_br:
            br = max(5, min(100, int(m_br.group(2))))
            actions.append(self._execute_tool(dev_id, "set_light", {"bright": br})[0])
            replies.append(f"已把屏幕背光和氛围灯亮度调到 {br}%。")
        elif any(k in t for k in ("太亮", "刺眼", "调暗", "暗一点", "柔和")):
            cur_br = int(st.get("bright", 50))
            new_br = max(10, min(30, cur_br - 25))
            actions.append(self._execute_tool(dev_id, "set_light", {"bright": new_br})[0])
            replies.append(f"马上调柔和！亮度已降到 {new_br}%。")
        elif any(k in t for k in ("太暗", "亮一点", "调亮", "最亮")):
            cur_br = int(st.get("bright", 40))
            new_br = 100 if "最亮" in t else min(100, max(75, cur_br + 30))
            actions.append(self._execute_tool(dev_id, "set_light", {"bright": new_br})[0])
            replies.append(f"亮起来啦！亮度已调到 {new_br}%。")

        color_map = {
            "暖白": "FFC48A", "白色": "FFFFFF", "白灯": "FFFFFF",
            "红色": "FF3B30", "红灯": "FF3B30", "绿色": "34C759", "绿灯": "34C759",
            "蓝色": "0A84FF", "蓝灯": "0A84FF", "冰蓝": "00F0FF", "青色": "00F0FF",
            "紫色": "BF5AF2", "紫灯": "BF5AF2", "粉色": "FF2D55", "粉灯": "FF2D55",
            "黄色": "FFCC00", "黄灯": "FFCC00", "橙色": "FF9500",
        }
        for cname, chex in color_map.items():
            if cname in t:
                actions.append(self._execute_tool(dev_id, "set_light", {"mode": 4, "rgb": chex})[0])
                replies.append(f"氛围灯已换成{cname}（#{chex}）✨")
                break

        # 9. 查环境 / 温湿度 / 闷不闷 / 空气质量
        if any(k in t for k in ("环境", "温度", "湿度", "空气", "闷", "热", "冷", "aqi", "co2", "tvoc", "通风")):
            if st:
                temp = float(st.get("temp", 0))
                humi = float(st.get("humidity", 0))
                aqi = int(st.get("aqi", 0))
                eco2 = int(st.get("eco2", 0))
                tvoc = int(st.get("tvoc", 0))
                tip = (
                    "空气偏闷，建议开窗透透气！" if aqi >= 3 or eco2 >= 1000
                    else "温度有点高，注意散热或开风~" if temp > 28.0
                    else "温度偏凉，注意添衣哦~" if temp < 18.0
                    else "整体挺舒适的！"
                )
                replies.insert(
                    0,
                    f"实时环境：{temp:.1f}°C、湿度 {humi:.1f}%、AQI {aqi}（{AQI_TEXT.get(aqi, '预热中')}）、"
                    f"eCO₂ {eco2} ppm、TVOC {tvoc} ppb。{tip}",
                )
            else:
                replies.insert(0, "我还没收到设备刚上报的传感器快照，稍等 2 秒再问我一次哦~")

        if replies:
            return "\n".join(replies), actions

        return (
            "收到啦！当前运行在【免 Key 本地智能模式】，你可以直接对我说：\n"
            "• 「现在屋里环境怎么样？」\n"
            "• 「我要写代码了」/「切到赛博朋克」/「听歌频谱」\n"
            "• 「太亮了调暗一点」/「把灯换成紫色」/「看时钟」\n"
            "• 「逗一下小宠物」/「晚安」\n"
            "（在 D:\\iot-lab\\ai-gateway\\.env 填入 DeepSeek/通义/豆包等 API Key 即可解锁自由大模型对话！）",
            actions,
        )

    def _handle_memory_request(self, dev_id, req):
        req_id = req.get('req_id')
        if not isinstance(req_id, str) or not req_id or len(req_id) > 128:
            return
        store = getattr(self, 'long_memory', None)
        ok, detail, items = False, '长期记忆暂不可用，请检查电脑网关。', []
        conflicts = []
        try:
            if store is not None:
                action = req['action'][7:]
                if action == 'list':
                    detail = '已读取长期记忆。'
                else:
                    result = store.mutate(dev_id, req_id, action, text=req.get('text',''),
                                          memory_id=req.get('memory_id'), revision=req.get('revision'))
                    detail = result['detail']
                items = store.list(dev_id)
                ok = True
        except ValueError as exc:
            detail = str(exc)
            if isinstance(exc, MemoryConflict): conflicts = exc.items
            if store is not None:
                try: items = store.list(dev_id)
                except (sqlite3.Error, OSError): pass
        except (sqlite3.Error, OSError):
            detail = '记忆读写失败，未确认保存，请刷新后核对。'
        body = dict(req_id=req_id, status='memory', ok=ok, reply=detail, memories=items, conflicts=conflicts)
        self.client.publish(f'iotlab/{dev_id}/ai/res', json.dumps(body,ensure_ascii=False),qos=1,retain=False)

    def _handle_ai_request(self, dev_id: str, raw: str) -> None:
        try:
            req = json.loads(raw)
        except json.JSONDecodeError:
            return
        if not isinstance(req, dict):
            return
        if isinstance(req.get('action'), str) and req['action'].startswith('memory_'):
            self._handle_memory_request(dev_id, req)
            return
        if req.get('action') == 'retry_mic':
            transfer_id=req.get('transfer_id')
            request_id=req.get('req_id')
            if isinstance(transfer_id,int) and 0<transfer_id<=0xffffffff and isinstance(request_id,str) and request_id:
                self.mic.retry(dev_id,transfer_id,request_id)
            return
        if req.get('action') == 'set_voice_style':
            req_id = str(req.get('req_id') or '')
            tone = req.get('speech_tone')
            if not req_id:
                return
            try:
                self.voice_settings.set(dev_id, tone)
                body = dict(req_id=req_id, status='voice_settings', speech_tone=tone, ok=True)
            except (ValueError, OSError):
                body = dict(req_id=req_id, status='voice_settings', ok=False)
            self.client.publish(f'iotlab/{dev_id}/ai/res', json.dumps(body), qos=1, retain=False)
            return
        if req.get('action') == 'stop_speech':
            target = str(req.get('req_id') or '')
            if target:
                self.speech.cancel(dev_id, target)
            return
        req_id = str(req.get("req_id") or int(time.time() * 1000))
        text = str(req.get("text") or "").strip()
        if not text:
            return
        context_args = {}
        if 'context' in req:
            try:
                context_args['context'] = validate_chat_context(req['context'])
            except ValueError:
                self._publish_res(dev_id, req_id, 'error', reply='会话记录格式无效，请新建对话后重试。')
                return

        with self.lock:
            key = (dev_id, req_id)
            if key in self.seen_requests:
                return
            self.seen_requests[key] = time.monotonic()
            if not hasattr(self,'latest_requests'): self.latest_requests={}
            previous = self.latest_requests.get(dev_id)
            self.latest_requests[dev_id] = req_id
            if len(self.seen_requests) > 256:
                self.seen_requests.pop(next(iter(self.seen_requests)))
        print(f"[ai-gw] <- iotlab/{dev_id}/ai/req ({req_id}): {text}", flush=True)
        self._publish_res(dev_id, req_id, "thinking")

        if previous and previous != req_id:
            self.speech.cancel(dev_id, previous)
        feed = None
        selected_tone = req.get('speech_tone')
        # Early speech is enabled for the cancellable local streaming transport.
        state = self._speech_state(dev_id) if hasattr(self, 'states') else {}
        early = (AI_API_KEY and selected_tone in ('calm','happy','gentle')
                 and os.environ.get('TTS_PROVIDER') == 'cosyvoice' and state.get('tts_stream'))
        try:
            command = parse_memory_command(text)
            if command is not None:
                store = getattr(self, 'long_memory', None)
                if store is None: raise RuntimeError('长期记忆暂不可用，请检查电脑网关')
                reply, actions = store.chat(dev_id, req_id, text), []
                if command[0] in ('save','delete_id','delete_text','update_id'):
                    self._publish_res(dev_id, req_id, 'memory_changed')
            elif (local_time_answer := clock_reply(text)) is not None:
                reply, actions = local_time_answer, []
                if 'context' not in req:
                    with self.lock:
                        history = self.history.setdefault(dev_id, [])
                        history.extend([{'role':'user','content':text}, {'role':'assistant','content':reply}])
                        del history[:-20]
            elif early:
                feed = ReplyFeed()
                self.speech.submit(dev_id, req_id, feed, selected_tone)
                turn_started=time.monotonic()
                def enqueue_sentence(sentence):
                    if feed.total==0:
                        print(f'[early-timing] {req_id} first_sentence_ms={int((time.monotonic()-turn_started)*1000)}',flush=True)
                    feed.put(sentence)
                sentences = Sentences(enqueue_sentence)
                visible = []
                last_partial = [0.0]
                def on_text(piece):
                    visible.append(piece)
                    sentences.push(piece)
                    raw_text = ''.join(visible)
                    # Do not expose partial leading metadata in the App.
                    if raw_text.lstrip().startswith('[') and ']' not in raw_text:
                        return
                    if not re.sub(r'\[tone:[^\]\r\n]*\]', '', raw_text, flags=re.I).strip():
                        return
                    clean, _ = extract_tone(raw_text)
                    now = time.monotonic()
                    if now-last_partial[0]>=.15:
                        self._publish_res(dev_id, req_id, 'partial', reply=clean)
                        last_partial[0]=now
                reply, actions = self._run_llm_turn(dev_id, text, on_text, **context_args)
                if not visible:
                    sentences.push(reply)
                sentences.push('', final=True)
                feed.finish()
                print(f'[early-timing] {req_id} llm_done_ms={int((time.monotonic()-turn_started)*1000)}',flush=True)
            elif AI_API_KEY:
                reply, actions = self._run_llm_turn(dev_id, text, **context_args)
            else:
                reply, actions = self._run_local_turn(dev_id, text)
            reply, tone = extract_tone(reply)
            # A per-request App selection is authoritative for the entire reply.
            selected_tone = req.get('speech_tone')
            tone = selected_tone if selected_tone in ('calm', 'happy', 'gentle') else resolve_tone(tone, self.voice_styles.get(dev_id))
            self._publish_res(dev_id, req_id, "done", reply=reply, actions=actions)
            if feed is None:
                self.speech.submit(dev_id, req_id, reply, tone=tone)
            print(f"[ai-gw] -> iotlab/{dev_id}/ai/res ({req_id}): {reply} | actions={actions}", flush=True)
        except urllib.error.HTTPError as e:
            if feed is not None: feed.finish('LLM request failed')
            err_body = e.read().decode("utf-8", "replace")[:200]
            msg = f"大模型接口返回错误 HTTP {e.code}：{err_body}"
            print(f"[ai-gw] ERROR: {msg}", flush=True)
            self._publish_res(dev_id, req_id, "error", reply=msg)
        except Exception as e:
            if feed is not None: feed.finish('LLM stream failed')
            msg = f"AI 网关处理异常：{e}"
            print(f"[ai-gw] ERROR: {msg}", flush=True)
            self._publish_res(dev_id, req_id, "error", reply=msg)

    def run_forever(self) -> None:
        self.client.connect(MQTT_HOST, MQTT_PORT, keepalive=30)
        self.client.loop_forever()


if __name__ == "__main__":
    gw = AiGateway()
    try:
        gw.run_forever()
    except KeyboardInterrupt:
        print("\n[ai-gw] stopped.", flush=True)
