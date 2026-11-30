// frida-core.h подключается первым: в нём glib и свои заголовки Windows
#include <frida-core.h>

#include "outline.h"

#include <nlohmann/json.hpp>

#include <chrono>
#include <condition_variable>
#include <format>
#include <mutex>
#include <thread>

using nlohmann::json;

namespace {

// Агент (тот же, что hazard_hook.js у Python-версии). Хук на ProcessEvent ставится
// только пока есть задания и сразу снимается — в простое нулевая нагрузка на игру.
const char* const AGENT_JS = R"JS(
'use strict';
let PE = null, PEfn = null, fnDepth = null, fnStencil = null, guobj = null;
let queue = [];
let listener = null;
let busy = false;
let gameTid = 0;
const pDepth = Memory.alloc(16);
const pStencil = Memory.alloc(16);
const DEAD = (1 << 21) | (1 << 28);   // EInternalObjectFlags: Garbage | Unreachable

function alive(obj, cls) {
  try {
    if (!obj.add(0x10).readPointer().equals(cls)) return false;
    const idx = obj.add(0xC).readU32();
    const objects = guobj.readPointer();
    const chunk = objects.add((idx >>> 16) * 8).readPointer();
    const item = chunk.add((idx & 0xFFFF) * 24);
    if (!item.add(8).readPointer().equals(obj)) return false;
    return (item.add(4).readU32() & DEAD) === 0;
  } catch (e) { return false; }
}

function runJobs() {
  const jobs = queue.splice(0, 128);
  let done = 0, skipped = 0;
  for (const j of jobs) {
    const obj = ptr(j.obj), cls = ptr(j.cls);
    if (!alive(obj, cls)) { skipped++; continue; }
    if (j.kind === 'stencil') { pStencil.writeS32(j.v); PEfn(obj, fnStencil, pStencil); }
    else { pDepth.writeU8(j.v ? 1 : 0); PEfn(obj, fnDepth, pDepth); }
    done++;
  }
  return { done, skipped };
}

function unhook() {
  if (listener && queue.length === 0) { listener.detach(); listener = null; }
}

function ensureHook() {
  if (listener || !gameTid) return;
  listener = Interceptor.attach(PE, {
    onEnter() {
      if (busy || queue.length === 0) return;
      if (this.threadId !== gameTid) return;
      busy = true;
      try { runJobs(); } catch (e) { send({ type: 'err', msg: e.toString() }); }
      busy = false;
      if (queue.length === 0) setTimeout(unhook, 0);
    }
  });
}

function detectGameThread(ms) {
  return new Promise(resolve => {
    const counts = {}; let n = 0;
    const l = Interceptor.attach(PE, {
      onEnter() { const t = this.threadId; counts[t] = (counts[t] || 0) + 1; n++; }
    });
    setTimeout(() => {
      l.detach();
      let best = 0, bc = -1;
      for (const k in counts) if (counts[k] > bc) { bc = counts[k]; best = parseInt(k); }
      resolve({ tid: best, calls: n, share: n ? bc / n : 0 });
    }, ms);
  });
}

rpc.exports = {
  async init(pe, fd, fs, go) {
    PE = ptr(pe); fnDepth = ptr(fd); fnStencil = ptr(fs); guobj = ptr(go);
    PEfn = new NativeFunction(PE, 'void', ['pointer', 'pointer', 'pointer']);
    const r = await detectGameThread(400);
    gameTid = r.tid;
    return r;
  },
  outline(items, stencil) {
    for (const it of items) {
      queue.push({ kind: 'stencil', obj: it[0], cls: it[1], v: stencil });
      queue.push({ kind: 'depth', obj: it[0], cls: it[1], v: 1 });
    }
    ensureHook();
    return queue.length;
  },
  clear(items) {
    for (const it of items) queue.push({ kind: 'depth', obj: it[0], cls: it[1], v: 0 });
    ensureHook();
    return queue.length;
  },
  pending() { return queue.length; },
  gamethread() { return gameTid; }
};
)JS";

std::string hex(uint64_t v) { return std::format("0x{:x}", v); }

std::string gerr(GError* e) {
    std::string s = e && e->message ? e->message : "?";
    if (e) g_error_free(e);
    return s;
}

}  // namespace

struct Outliner::Impl {
    FridaDeviceManager* mgr = nullptr;
    FridaDevice* dev = nullptr;
    FridaSession* session = nullptr;
    FridaScript* script = nullptr;

    std::mutex m;
    std::condition_variable cv;
    int next_id = 1;
    std::map<int, json> replies;   // id -> ["ok", value] / ["error", text]
    std::string agent_error;

    static void on_message(FridaScript*, const gchar* message, GBytes*, gpointer user) {
        auto* self = static_cast<Impl*>(user);
        json msg = json::parse(message, nullptr, false);
        if (!msg.is_object()) return;
        const std::string type = msg.value("type", "");
        std::lock_guard lk(self->m);
        if (type == "send") {
            const json& p = msg["payload"];
            if (p.is_array() && p.size() >= 3 && p[0] == "frida:rpc" && p[1].is_number_integer()) {
                json r = json::array({p[2], p.size() > 3 ? p[3] : json()});
                self->replies[p[1].get<int>()] = std::move(r);
                self->cv.notify_all();
            } else if (p.is_object() && p.value("type", "") == "err") {
                self->agent_error = p.value("msg", "?").substr(0, 60);
            }
        } else if (type == "error") {
            self->agent_error = msg.value("description", "ошибка агента").substr(0, 60);
            self->cv.notify_all();
        }
    }

    // RPC-вызов экспорта агента; бросает std::runtime_error
    json call(const char* method, json args, int timeout_ms = 3000) {
        int id;
        {
            std::lock_guard lk(m);
            id = next_id++;
        }
        const std::string req = json::array({"frida:rpc", id, "call", method, std::move(args)}).dump();
        frida_script_post(script, req.c_str(), nullptr);
        std::unique_lock lk(m);
        if (!cv.wait_for(lk, std::chrono::milliseconds(timeout_ms), [&] { return replies.contains(id); }))
            throw std::runtime_error(std::string("агент не ответил на ") + method);
        json r = std::move(replies[id]);
        replies.erase(id);
        if (r[0] != "ok") throw std::runtime_error(std::string("агент: ") + r[1].dump().substr(0, 60));
        return r[1];
    }

    void close() {
        if (script) {
            frida_script_unload_sync(script, nullptr, nullptr);
            frida_unref(script);
            script = nullptr;
        }
        if (session) {
            frida_session_detach_sync(session, nullptr, nullptr);
            frida_unref(session);
            session = nullptr;
        }
        if (dev) {
            frida_unref(dev);
            dev = nullptr;
        }
        if (mgr) {
            frida_device_manager_close_sync(mgr, nullptr, nullptr);
            frida_unref(mgr);
            mgr = nullptr;
        }
    }
};

Outliner::Outliner() : d_(std::make_unique<Impl>()) {}
Outliner::~Outliner() { stop(true); }

bool Outliner::start(const OutlineInit& in, std::string& err) {
    static std::once_flag once;
    std::call_once(once, [] { frida_init(); });
    GError* e = nullptr;
    d_->mgr = frida_device_manager_new();
    d_->dev = frida_device_manager_get_device_by_type_sync(d_->mgr, FRIDA_DEVICE_TYPE_LOCAL, 0, nullptr, &e);
    if (e) {
        err = "frida: " + gerr(e);
        d_->close();
        return false;
    }
    d_->session = frida_device_attach_sync(d_->dev, in.pid, nullptr, nullptr, &e);
    if (e) {
        err = "attach: " + gerr(e);
        d_->close();
        return false;
    }
    FridaScriptOptions* opts = frida_script_options_new();
    frida_script_options_set_name(opts, "kletka_outline");
    frida_script_options_set_runtime(opts, FRIDA_SCRIPT_RUNTIME_QJS);
    d_->script = frida_session_create_script_sync(d_->session, AGENT_JS, opts, nullptr, &e);
    g_object_unref(opts);
    if (e) {
        err = "script: " + gerr(e);
        d_->close();
        return false;
    }
    g_signal_connect(d_->script, "message", G_CALLBACK(Impl::on_message), d_.get());
    frida_script_load_sync(d_->script, nullptr, &e);
    if (e) {
        err = "load: " + gerr(e);
        d_->close();
        return false;
    }
    try {
        json r = d_->call("init", json::array({hex(in.process_event), hex(in.fn_depth), hex(in.fn_stencil),
                                               hex(in.guobj)}), 5000);
        if (!r.is_object() || !r.value("tid", 0)) {
            err = "не определён игровой поток (игра на паузе?)";
            d_->close();
            return false;
        }
    } catch (const std::exception& ex) {
        err = ex.what();
        d_->close();
        return false;
    }
    ok_ = true;
    return true;
}

size_t Outliner::pending() const { return 0; }   // агент Frida выполняет сразу
bool pe_post(uint64_t, uint64_t, uint64_t, const std::vector<uint8_t>&) { return false; }   // снаружи нечем
bool pe_post_guard(uint64_t, uint64_t, uint64_t, const std::vector<uint8_t>&, uint64_t, uint64_t) { return false; }
bool pe_post_then(uint64_t, uint64_t, uint64_t, std::vector<uint8_t>, std::function<void(std::vector<uint8_t>&)>) {
    return false;
}
void pe_now(uint64_t, uint64_t, uint64_t, void*) {}

std::string Outliner::status() const {
    if (!ok_) return "выкл";
    std::lock_guard lk(d_->m);
    return d_->agent_error.empty() ? std::string("вкл") : "ошибка: " + d_->agent_error;
}

static json pairs(const std::vector<Outliner::Comp>& v) {
    json a = json::array();
    for (auto [o, c] : v) a.push_back(json::array({hex(o), hex(c)}));
    return a;
}

int Outliner::sync_traps(const std::vector<Comp>& live, int stencil) {
    if (!ok_) return 0;
    std::unordered_map<uint64_t, uint64_t> want;
    for (auto [c, k] : live)
        if (k) want[c] = k;
    std::vector<Comp> gone, fresh;
    for (auto it = applied_.begin(); it != applied_.end();) {
        if (!want.contains(it->first)) {
            gone.emplace_back(it->first, it->second);
            it = applied_.erase(it);
        } else {
            ++it;
        }
    }
    for (auto [c, k] : want)
        if (!applied_.contains(c)) fresh.emplace_back(c, k);
    if (!gone.empty()) d_->call("clear", json::array({pairs(gone)}));
    if (!fresh.empty()) {
        d_->call("outline", json::array({pairs(fresh), stencil}));
        for (auto [c, k] : fresh) applied_[c] = touched_[c] = k;
    }
    return int(fresh.size());
}

int Outliner::sync_items(const std::map<uint64_t, std::pair<uint64_t, int>>& live) {
    if (!ok_) return 0;
    // выпавшие из списка: подобранный предмет уничтожен (снимать нечего), а открытый
    // холодильник / разбитый ящик ЖИВ — с него обводку надо снять. Мёртвые агент пропустит.
    std::vector<Comp> removed;
    for (auto it = items_.begin(); it != items_.end();) {
        if (!live.contains(it->first)) {
            if (it->second.first) removed.emplace_back(it->first, it->second.first);
            it = items_.erase(it);
        } else {
            ++it;
        }
    }
    if (!removed.empty()) d_->call("clear", json::array({pairs(removed)}));
    std::map<int, std::vector<Comp>> by_stencil;
    int n = 0;
    for (const auto& [m, v] : live) {
        auto it = items_.find(m);
        if (it != items_.end() && it->second == v) continue;
        if (v.first) by_stencil[v.second].emplace_back(m, v.first);
        items_[m] = v;
        touched_[m] = v.first;
        ++n;
    }
    for (const auto& [st, lst] : by_stencil) d_->call("outline", json::array({pairs(lst), st}));
    return n;
}

int Outliner::scrub(const std::vector<Comp>& meshes) {
    if (!ok_) return 0;
    std::vector<Comp> bad;
    for (auto [m, k] : meshes)
        if (touched_.contains(m) && !applied_.contains(m) && !items_.contains(m)) {
            touched_.erase(m);
            if (k) bad.emplace_back(m, k);
        }
    if (!bad.empty()) d_->call("clear", json::array({pairs(bad)}));
    return int(bad.size());
}

void Outliner::clear() {
    if (!ok_ || (applied_.empty() && items_.empty())) return;
    std::vector<Comp> all;
    for (auto [c, k] : applied_) all.emplace_back(c, k);
    for (const auto& [m, v] : items_)
        if (v.first) all.emplace_back(m, v.first);
    applied_.clear();
    items_.clear();
    try {
        d_->call("clear", json::array({pairs(all)}));
        for (int k = 0; k < 30; ++k) {   // дать игровому потоку выполнить
            if (d_->call("pending", json::array()).get<int>() == 0) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
    } catch (...) {
    }
}

void Outliner::stop(bool restore) {
    if (restore) clear();
    if (d_) d_->close();
    ok_ = false;
}

bool Outliner::call(uint64_t, uint64_t, uint64_t, const std::vector<uint8_t>&, uint64_t, uint64_t) { return false; }
uint32_t Outliner::call_id(uint64_t, uint64_t, uint64_t, const std::vector<uint8_t>&, uint64_t, uint64_t) { return 0; }
bool Outliner::take_result(uint32_t, std::vector<uint8_t>&) { return false; }
