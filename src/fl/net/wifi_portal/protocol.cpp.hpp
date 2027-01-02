// IWYU pragma: private

/// @file fl/net/wifi_portal/protocol.cpp.hpp
/// @brief Pure C++ protocol, DNS captive-portal responder, HTTP parser,
///        JSON codec, CRC32 multi-Wi-Fi CredentialTable, literature-backed
///        RoamController (EWMA + dwell + 3GPP Event A3 hysteresis/TTT +
///        sliding-window anti-flap), fleet PeerTable, CredentialTxn, and
///        embedded HTML UI for fl::net::WifiPortal.

#include "fl/net/json_unicode.h"
#include "fl/net/wifi_portal/protocol.h"

#include "fl/stl/cstring.h"
#include "fl/stl/hash.h"
#include "fl/stl/noexcept.h"
#include "fl/stl/stdint.h"

namespace fl {
namespace net {
namespace wifi_portal {

namespace {

constexpr u32 kCredBlobMagic = 0x464C5731u;  // "FLW1"
constexpr u8 kCredBlobVersionV1 = 1u;
constexpr u8 kCredBlobVersion = 2u;
constexpr u8 kCredFlagLastGood = 1u;
constexpr u8 kCredFlagPinned = 2u;
constexpr u8 kCredFlagNoShare = 4u;
constexpr i8 kFastRecoveryMinRssi = -75;

inline void scrubMem(void* ptr, size_t len) FL_NO_EXCEPT {
    if (!ptr || len == 0u) return;
    volatile u8* p = static_cast<volatile u8*>(ptr);
    for (size_t i = 0u; i < len; ++i) {
        p[i] = 0u;
    }
}

inline u32 crc32Compute(fl::span<const u8> data) FL_NO_EXCEPT {
    u32 crc = 0xFFFFFFFFu;
    for (size_t i = 0u; i < data.size(); ++i) {
        crc ^= data[i];
        for (int b = 0; b < 8; ++b) {
            const u32 mask = static_cast<u32>(0u - (crc & 1u));
            crc = (crc >> 1) ^ (0xEDB88320u & mask);
        }
    }
    return ~crc;
}

inline void writeU32Le(u8* dst, u32 v) FL_NO_EXCEPT {
    dst[0] = static_cast<u8>(v & 0xFFu);
    dst[1] = static_cast<u8>((v >> 8) & 0xFFu);
    dst[2] = static_cast<u8>((v >> 16) & 0xFFu);
    dst[3] = static_cast<u8>((v >> 24) & 0xFFu);
}

inline u32 readU32Le(const u8* src) FL_NO_EXCEPT {
    return static_cast<u32>(src[0]) |
           (static_cast<u32>(src[1]) << 8) |
           (static_cast<u32>(src[2]) << 16) |
           (static_cast<u32>(src[3]) << 24);
}

inline u32 hashSsidSmall(const char* s) FL_NO_EXCEPT {
    u32 h = 2166136261u;
    if (!s) return h;
    while (*s != '\0') {
        h ^= static_cast<u8>(*s++);
        h *= 16777619u;
    }
    return h;
}

// Fixed-capacity string builder (never overflows, always NUL-terminated).
class StrWriter {
  public:
    StrWriter(char* buf, size_t cap) FL_NO_EXCEPT : mBuf(buf), mCap(cap), mLen(0u) {
        if (mBuf && mCap > 0u) {
            mBuf[0] = '\0';
        }
    }

    bool appendChar(char c) FL_NO_EXCEPT {
        if (!mBuf || mCap == 0u || mLen + 1u >= mCap) {
            return false;
        }
        mBuf[mLen++] = c;
        mBuf[mLen] = '\0';
        return true;
    }

    bool appendStr(const char* s) FL_NO_EXCEPT {
        if (!s) return true;
        while (*s != '\0') {
            if (!appendChar(*s++)) return false;
        }
        return true;
    }

    bool appendU32(u32 v) FL_NO_EXCEPT {
        char tmp[16];
        size_t n = 0u;
        if (v == 0u) {
            return appendChar('0');
        }
        while (v > 0u && n < sizeof(tmp)) {
            tmp[n++] = static_cast<char>('0' + (v % 10u));
            v /= 10u;
        }
        while (n > 0u) {
            if (!appendChar(tmp[--n])) return false;
        }
        return true;
    }

    bool appendI32(i32 v) FL_NO_EXCEPT {
        if (v < 0) {
            if (!appendChar('-')) return false;
            const u32 mag = static_cast<u32>(-(v + 1)) + 1u;
            return appendU32(mag);
        }
        return appendU32(static_cast<u32>(v));
    }

    bool appendJsonString(const char* s) FL_NO_EXCEPT {
        if (!appendChar('"')) return false;
        if (s) {
            for (size_t i = 0u; s[i] != '\0'; ++i) {
                const u8 ch = static_cast<u8>(s[i]);
                if (ch == '"' || ch == '\\') {
                    if (!appendChar('\\') || !appendChar(static_cast<char>(ch))) return false;
                } else if (ch == '\n') {
                    if (!appendStr("\\n")) return false;
                } else if (ch == '\r') {
                    if (!appendStr("\\r")) return false;
                } else if (ch == '\t') {
                    if (!appendStr("\\t")) return false;
                } else if (ch < 0x20u) {
                    static constexpr char kHex[] = "0123456789abcdef";
                    if (!appendStr("\\u00") || !appendChar(kHex[(ch >> 4) & 0x0Fu]) ||
                        !appendChar(kHex[ch & 0x0Fu])) {
                        return false;
                    }
                } else {
                    if (!appendChar(static_cast<char>(ch))) return false;
                }
            }
        }
        return appendChar('"');
    }

    size_t len() const FL_NO_EXCEPT { return mLen; }

    // Drop everything written after `len`.
    void rewind(size_t len) FL_NO_EXCEPT {
        if (!mBuf || len >= mLen) return;
        mLen = len;
        mBuf[mLen] = '\0';
    }

  private:
    char* mBuf;
    size_t mCap;
    size_t mLen;
};

inline void copyStr(char* dst, size_t cap, const char* src) FL_NO_EXCEPT {
    if (!dst || cap == 0u) return;
    dst[0] = '\0';
    if (!src) return;
    const size_t n = fl::strlen(src);
    const size_t c = n < (cap - 1u) ? n : (cap - 1u);
    fl::memcpy(dst, src, c);
    dst[c] = '\0';
}

inline bool isSpace(char c) FL_NO_EXCEPT {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

inline int hexDigit(char c) FL_NO_EXCEPT {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
    if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
    return -1;
}

inline char toLowerAscii(char c) FL_NO_EXCEPT {
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}

inline bool startsWithNoCase(const char* s, size_t s_len, const char* prefix) FL_NO_EXCEPT {
    const size_t plen = fl::strlen(prefix);
    if (s_len < plen) return false;
    for (size_t i = 0u; i < plen; ++i) {
        if (toLowerAscii(s[i]) != toLowerAscii(prefix[i])) return false;
    }
    return true;
}

// Minimal flat JSON object reader (no heap, handles escaped strings, ints, bools).
class JsonScanner {
  private:
    const char* mData;
    size_t mLen;
    size_t mPos;

  public:
    JsonScanner(const char* data, size_t len) FL_NO_EXCEPT : mData(data), mLen(len), mPos(0u) {}

    void skipWs() FL_NO_EXCEPT {
        while (mPos < mLen && isSpace(mData[mPos])) {
            ++mPos;
        }
    }

    bool consume(char expected) FL_NO_EXCEPT {
        skipWs();
        if (mPos < mLen && mData[mPos] == expected) {
            ++mPos;
            return true;
        }
        return false;
    }

    bool peek(char& out) FL_NO_EXCEPT {
        skipWs();
        if (mPos < mLen) {
            out = mData[mPos];
            return true;
        }
        return false;
    }

    bool readString(char* out, size_t cap, bool& truncated) FL_NO_EXCEPT {
        truncated = false;
        skipWs();
        if (mPos >= mLen || mData[mPos] != '"') return false;
        ++mPos;
        size_t w = 0u;
        if (out && cap > 0u) out[0] = '\0';
        while (mPos < mLen) {
            const char c = mData[mPos++];
            if (c == '"') {
                if (out && cap > 0u) out[w] = '\0';
                return true;
            }
            char decoded = c;
            if (c == '\\') {
                if (mPos >= mLen) return false;
                const char esc = mData[mPos++];
                switch (esc) {
                    case '"': decoded = '"'; break;
                    case '\\': decoded = '\\'; break;
                    case '/': decoded = '/'; break;
                    case 'n': decoded = '\n'; break;
                    case 'r': decoded = '\r'; break;
                    case 't': decoded = '\t'; break;
                    case 'b': decoded = '\b'; break;
                    case 'f': decoded = '\f'; break;
                    case 'u': {
                        char utf8[4] = {};
                        size_t n = 0u;
                        const size_t used = fl::net::detail::decodeJsonUnicodeEscape(
                            mData + mPos, mLen - mPos, utf8, n);
                        if (used == 0u) return false;
                        mPos += used;
                        if (out && cap > 0u) {
                            // Never store part of a multi-byte character.
                            if (!truncated && w + n < cap) {
                                for (size_t i = 0u; i < n; ++i) out[w++] = utf8[i];
                            } else {
                                truncated = true;
                            }
                        }
                        continue;
                    }
                    default: return false;
                }
            }
            if (out && cap > 0u) {
                // Nothing follows a skipped character: keep a clean prefix.
                if (!truncated && w + 1u < cap) {
                    out[w++] = decoded;
                } else {
                    truncated = true;
                }
            }
        }
        return false;
    }

    bool readInt(i64& out) FL_NO_EXCEPT {
        skipWs();
        if (mPos >= mLen) return false;
        bool neg = false;
        if (mData[mPos] == '-') {
            neg = true;
            ++mPos;
        }
        if (mPos >= mLen || mData[mPos] < '0' || mData[mPos] > '9') return false;
        constexpr u64 kMaxPos = 0x7FFFFFFFFFFFFFFFull;
        constexpr u64 kMaxNeg = 0x8000000000000000ull;
        const u64 limit = neg ? kMaxNeg : kMaxPos;
        u64 acc = 0u;
        while (mPos < mLen && mData[mPos] >= '0' && mData[mPos] <= '9') {
            const u64 digit = static_cast<u64>(mData[mPos++] - '0');
            if (acc > (limit - digit) / 10u) {
                return false;
            }
            acc = acc * 10u + digit;
        }
        if (neg) {
            out = (acc == kMaxNeg) ? static_cast<i64>(kMaxNeg)
                                   : static_cast<i64>(0u - acc);
        } else {
            out = static_cast<i64>(acc);
        }
        return true;
    }

    bool readBool(bool& out) FL_NO_EXCEPT {
        skipWs();
        if (mPos + 4u <= mLen && fl::memcmp(mData + mPos, "true", 4u) == 0) {
            mPos += 4u;
            out = true;
            return true;
        }
        if (mPos + 5u <= mLen && fl::memcmp(mData + mPos, "false", 5u) == 0) {
            mPos += 5u;
            out = false;
            return true;
        }
        i64 num = 0;
        if (readInt(num)) {
            out = (num != 0);
            return true;
        }
        return false;
    }

    bool skipValue(int depth = 0) FL_NO_EXCEPT {
        if (depth > 4) return false;
        char ch = 0;
        if (!peek(ch)) return false;
        if (ch == '"') {
            bool trunc = false;
            return readString(nullptr, 0u, trunc);
        }
        if (ch == '\x7b') {
            ++mPos;
            if (consume('\x7d')) return true;
            while (true) {
                bool trunc = false;
                if (!readString(nullptr, 0u, trunc) || !consume(':') ||
                    !skipValue(depth + 1)) {
                    return false;
                }
                if (consume('\x7d')) return true;
                if (!consume(',')) return false;
            }
        }
        if (ch == '[') {
            ++mPos;
            if (consume(']')) return true;
            while (true) {
                if (!skipValue(depth + 1)) return false;
                if (consume(']')) return true;
                if (!consume(',')) return false;
            }
        }
        while (mPos < mLen && !isSpace(mData[mPos]) &&
               mData[mPos] != ',' && mData[mPos] != '\x7d' && mData[mPos] != ']') {
            ++mPos;
        }
        return true;
    }
};

// Compact, dark-themed, zero-dependency captive portal page.
// Works natively inside iOS/Android/macOS/Windows captive portal sheets.
inline fl::span<const char> portalHtmlSpan() FL_NO_EXCEPT {
    static constexpr char kHtml[] =
        "<!doctype html><html lang=en><head><meta charset=utf-8>"
        "<meta name=viewport content='width=device-width,initial-scale=1'>"
        "<title>FastLED Wi-Fi Setup</title><style>"
        "*{box-sizing:border-box}body{margin:0;padding:16px;background:#0e1116;color:#e8edf5;"
        "font:15px/1.45 -apple-system,BlinkMacSystemFont,Segoe UI,Roboto,sans-serif}"
        ".c{max-width:440px;margin:0 auto}.card{background:#161b24;border:1px solid #262f3f;"
        "border-radius:14px;padding:16px;margin-bottom:14px}"
        "h1{margin:0 0 4px;font-size:20px;color:#ff944d}h2{margin:0 0 10px;font-size:15px;color:#b8c4d9}"
        ".sub{color:#8b98ad;font-size:13px;margin-bottom:12px}"
        ".pill{display:inline-block;padding:3px 9px;border-radius:999px;font-size:12px;font-weight:600;"
        "background:#232c3d;color:#9cc2ff}.ok{background:#163826;color:#6ee7a8}.err{background:#3d1a1f;color:#ff8a96}"
        "label{display:block;font-size:13px;color:#9aa7bd;margin:10px 0 4px}"
        "input[type=text],input[type=password],select{width:100%;padding:10px 12px;border-radius:9px;"
        "border:1px solid #2d384c;background:#0e131b;color:#f3f6fb;font-size:15px}"
        ".chk{display:flex;align-items:center;gap:8px;margin-top:12px;font-size:13px;color:#cdd7e6}"
        "button{width:100%;margin-top:12px;padding:11px;border:0;border-radius:10px;font-size:15px;"
        "font-weight:600;cursor:pointer;background:#ff7a29;color:#111}.btn2{background:#242e40;color:#dce5f5}"
        ".btnSm{width:auto;margin:0;padding:4px 9px;font-size:12px;background:#3a2026;color:#ffb4bd}"
        "button:disabled{opacity:.5;cursor:default}"
        ".net{display:flex;justify-content:space-between;align-items:center;padding:9px 10px;"
        "border-radius:8px;cursor:pointer;border:1px solid #222b3a;margin-bottom:6px;background:#10151e}"
        ".net:hover{border-color:#ff7a29}.dim{color:#8190a8;font-size:12px}"
        ".msg{margin-top:10px;font-size:13px;white-space:pre-line}</style></head><body>"
        "<div class=c><div class=card><h1 id=dev>FastLED Wi-Fi Setup</h1>"
        "<div class=sub id=ap>Offline recovery portal</div>"
        "<span class=pill id=st>Checking...</span><div class=msg id=info></div></div>"
        "<div class=card><h2>2.4 GHz Wi-Fi Network</h2>"
        "<button class=btn2 id=scanBtn onclick='doScan()'>Scan 2.4 GHz Networks</button>"
        "<div id=nets style='margin-top:10px'></div>"
        "<label for=ssid>Wi-Fi Name (SSID)</label><input id=ssid type=text maxlength=32 autocomplete=off>"
        "<label for=pass>Password</label><input id=pass type=password maxlength=64 autocomplete=off>"
        "<label for=prio>Priority</label><select id=prio>"
        "<option value=200>Primary Home Wi-Fi (200)</option>"
        "<option value=150 selected>Standard (150)</option>"
        "<option value=80>Backup / Hotspot (80)</option></select>"
        "<label class=chk id=shareRow style='display:none'><input id=share type=checkbox checked>Share with nearby FastLED devices automatically</label>"
        "<button id=saveBtn onclick='doSave()'>Connect</button>"
        "<div class=msg id=out></div></div>"
        "<div class=card><h2>Saved Networks</h2><div id=saved class=dim>Loading...</div></div>"
        "<div class=card><h2>Nearby FastLED Fleet</h2><div id=peers class=dim>Scanning for siblings...</div></div></div>"
        "<script>"
        "const $=id=>document.getElementById(id);"
        "function esc(s){return String(s||'').replace(/[&<>\"']/g,c=>({'&':'&amp;','<':'&lt;','>':'&gt;','\"':'&quot;',\"'\":'&#39;'}[c]));}"
        "async function refreshStatus(){"
        "try{const r=await fetch('/api/status');const d=await r.json();"
        "$('dev').textContent='FastLED · '+(d.device||'Device');"
        "$('shareRow').style.display=d.can_share?'':'none';"
        "$('ap').textContent='Setup AP: '+(d.ap_ssid||'');"
        "const p=$('st');p.className='pill '+(d.wifi?'ok':(d.err?'err':''));"
        "p.textContent=d.testing?'Testing Wi-Fi...':d.sharing?'Sharing with siblings...':d.wifi?('Connected: '+d.ip):'Waiting for Wi-Fi';"
        "$('info').textContent=(d.ssid?('SSID: '+d.ssid+' ('+d.rssi+' dBm)'):'No active Wi-Fi connection')+(d.shared?('\\nShared with '+d.shared+' sibling(s)'):'')+(d.err?('\\n'+d.err):'');"
        "}catch(e){}}"
        "async function refreshSaved(){"
        "try{const r=await fetch('/api/networks');const d=await r.json();const list=d.networks||[];"
        "const box=$('saved');box.innerHTML='';"
        "if(!list.length){box.textContent='No saved networks yet.';return;}"
        "list.forEach(n=>{const row=document.createElement('div');row.className='net';"
        "const left=document.createElement('div');left.textContent=String(n.ssid||'')+(n.last_good?' ★':'');"
        "const sub=document.createElement('div');sub.className='dim';sub.textContent='Priority '+n.priority+(n.backed_off?' · backoff':'');"
        "left.appendChild(sub);"
        "const btn=document.createElement('button');btn.className='btnSm';btn.textContent='Forget';btn.onclick=()=>doForget(n.ssid);"
        "row.appendChild(left);row.appendChild(btn);box.appendChild(row);});"
        "}catch(e){}}"
        "async function doForget(ssid){try{await fetch('/api/forget',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify({ssid})});refreshSaved();}catch(e){}}"
        "async function doScan(){$('scanBtn').disabled=true;$('scanBtn').textContent='Scanning...';"
        "try{let d=await (await fetch('/api/scan')).json();"
        "for(let i=0;d.scanning&&i<15;i++){await new Promise(f=>setTimeout(f,1000));"
        "d=await (await fetch('/api/scan?cached=1')).json();}"
        "const box=$('nets');box.innerHTML='';"
        "(d.nets||[]).forEach(n=>{const b=document.createElement('div');b.className='net';"
        "b.innerHTML='<span>'+esc(n.ssid)+'</span><span class=dim>'+(n.open?'Open':'WPA')+' · '+n.rssi+' dBm</span>';"
        "b.onclick=()=>{$('ssid').value=n.ssid;$('pass').focus();};box.appendChild(b);});"
        "const pb=$('peers');const sibs=d.siblings||[];"
        "pb.innerHTML=sibs.length?sibs.map(s=>'<div class=net><span>'+esc(s.name)+'</span><span class=dim>'+(s.needs_wifi?'Needs Wi-Fi':'Online '+esc(s.ip||''))+' · '+s.rssi+' dBm</span></div>').join(''):'No other FastLED devices detected nearby.';"
        "}catch(e){$('nets').textContent='Scan failed';}"
        "$('scanBtn').disabled=false;$('scanBtn').textContent='Scan 2.4 GHz Networks';}"
        "async function doSave(){const ssid=$('ssid').value;const pass=$('pass').value;const priority=parseInt($('prio').value,10)||150;"
        "if(!ssid){$('out').textContent='Enter a Wi-Fi SSID first.';return;}"
        "$('saveBtn').disabled=true;$('out').textContent='Testing credentials in RAM (safe rollback if wrong)...';"
        "try{const r=await fetch('/api/wifi',{method:'POST',headers:{'Content-Type':'application/json'},"
        "body:JSON.stringify({ssid,pass,priority,share:$('shareRow').style.display?undefined:$('share').checked})});const d=await r.json();"
        "$('out').textContent=d.ok?'Testing Wi-Fi... keep this page open for a few seconds.':('Error: '+(d.err||'rejected'));"
        "}catch(e){$('out').textContent='Request failed';}"
        "setTimeout(()=>{$('saveBtn').disabled=false;refreshSaved();},4000);}"
        "refreshStatus();refreshSaved();doScan();setInterval(refreshStatus,2000);"
        "</script></body></html>";
    return fl::span<const char>(kHtml, sizeof(kHtml) - 1u);
}

}  // namespace

// ---------------------------------------------------------------------------
// CredentialTxn
// ---------------------------------------------------------------------------

void CredentialTxn::start(const Credentials& creds, u32 now_ms, u32 timeout_ms) FL_NO_EXCEPT {
    mPending = creds;
    mStartedMs = now_ms;
    mTimeoutMs = (timeout_ms == 0u) ? 15000u : timeout_ms;
    mActive = true;
}

void CredentialTxn::cancel() FL_NO_EXCEPT {
    scrubMem(mPending.mPass, sizeof(mPending.mPass));
    mPending = Credentials{};
    mActive = false;
}

void CredentialTxn::markCommitted() FL_NO_EXCEPT {
    mActive = false;
}

TxnAction CredentialTxn::onWifiConnected(const char* connected_ssid) FL_NO_EXCEPT {
    if (!mActive || !connected_ssid || connected_ssid[0] == '\0') {
        return TxnAction::NONE;
    }
    if (fl::strcmp(connected_ssid, mPending.mSsid) == 0) {
        return TxnAction::COMMIT;
    }
    return TxnAction::NONE;
}

TxnAction CredentialTxn::onAuthFailure() FL_NO_EXCEPT {
    if (!mActive) return TxnAction::NONE;
    return TxnAction::ROLLBACK_AUTH_FAIL;
}

TxnAction CredentialTxn::pollTimeout(u32 now_ms) FL_NO_EXCEPT {
    if (!mActive) return TxnAction::NONE;
    if (static_cast<u32>(now_ms - mStartedMs) >= mTimeoutMs) {
        return TxnAction::ROLLBACK_TIMEOUT;
    }
    return TxnAction::NONE;
}

// ---------------------------------------------------------------------------
// CredentialTable (Multi-Wi-Fi with Priority, Backoff & CRC32 Blob Codec)
// ---------------------------------------------------------------------------

void CredentialTable::clear() FL_NO_EXCEPT {
    for (size_t i = 0u; i < kMaxSavedNetworks; ++i) {
        scrubMem(mEntries[i].mPass, sizeof(mEntries[i].mPass));
        mEntries[i] = NetworkRecord{};
    }
    mCount = 0u;
}

bool CredentialTable::upsert(const char* ssid, const char* pass, u8 priority,
                             bool mark_last_good) FL_NO_EXCEPT {
    if (!ssid || ssid[0] == '\0') return false;
    const size_t slen = fl::strlen(ssid);
    if (slen > kMaxSsidLen) return false;
    if (pass && fl::strlen(pass) > kMaxPassLen) return false;

    size_t idx = mCount;
    for (size_t i = 0u; i < mCount; ++i) {
        if (fl::strcmp(mEntries[i].mSsid, ssid) == 0) {
            idx = i;
            break;
        }
    }

    if (idx >= kMaxSavedNetworks) {
        // Anti-brick eviction: NEVER evict `mPinned` or `mLastGood` when an
        // unpinned non-last-good slot exists; evict lowest-priority eligible slot.
        size_t victim = kMaxSavedNetworks;
        u8 min_prio = 255u;
        for (size_t i = 0u; i < mCount; ++i) {
            if (mEntries[i].mLastGood || mEntries[i].mPinned) continue;
            if (victim >= kMaxSavedNetworks || mEntries[i].mPriority <= min_prio) {
                min_prio = mEntries[i].mPriority;
                victim = i;
            }
        }
        // Fallback if all remaining non-last-good slots are pinned: take the
        // unpinned last-good slot. A pinned entry is never evicted.
        if (victim >= kMaxSavedNetworks) {
            min_prio = 255u;
            for (size_t i = 0u; i < mCount; ++i) {
                if (mEntries[i].mPinned) continue;
                if (victim >= kMaxSavedNetworks || mEntries[i].mPriority <= min_prio) {
                    min_prio = mEntries[i].mPriority;
                    victim = i;
                }
            }
        }
        if (victim >= kMaxSavedNetworks) {
            return false;  // Every slot is pinned.
        }
        scrubMem(mEntries[victim].mPass, sizeof(mEntries[victim].mPass));
        mEntries[victim] = NetworkRecord{};
        idx = victim;
    } else if (idx == mCount) {
        mEntries[idx] = NetworkRecord{};
        ++mCount;
    }

    NetworkRecord& rec = mEntries[idx];
    copyStr(rec.mSsid, sizeof(rec.mSsid), ssid);
    copyStr(rec.mPass, sizeof(rec.mPass), pass ? pass : "");
    rec.mPriority = priority;
    rec.mConsecutiveFailures = 0u;
    rec.mAuthFailed = false;
    rec.mHasBackoff = false;
    rec.mBackoffStartedMs = 0u;
    rec.mBackoffDurationMs = 0u;
    if (mark_last_good) {
        for (size_t i = 0u; i < mCount; ++i) {
            mEntries[i].mLastGood = (i == idx);
        }
    }
    return true;
}

bool CredentialTable::setShareAllowed(const char* ssid, bool allowed) FL_NO_EXCEPT {
    if (!ssid || ssid[0] == '\0') return false;
    for (size_t i = 0u; i < mCount; ++i) {
        if (fl::strcmp(mEntries[i].mSsid, ssid) == 0) {
            mEntries[i].mNoShare = !allowed;
            return true;
        }
    }
    return false;
}

bool mayShareCredentials(const Options& opts, bool has_fleet_key) FL_NO_EXCEPT {
    // peer_auth_mode is deliberately not consulted: no mode shares without a key.
    return opts.enable_peer_sharing && has_fleet_key;
}

bool mayShareNetwork(const Options& opts, bool has_fleet_key,
                     const CredentialTable& table, const char* ssid) FL_NO_EXCEPT {
    const NetworkRecord* rec = table.find(ssid);
    return rec && !rec->mNoShare && mayShareCredentials(opts, has_fleet_key);
}

bool CredentialTable::remove(const char* ssid) FL_NO_EXCEPT {
    if (!ssid || ssid[0] == '\0') return false;
    for (size_t i = 0u; i < mCount; ++i) {
        if (fl::strcmp(mEntries[i].mSsid, ssid) == 0) {
            scrubMem(mEntries[i].mPass, sizeof(mEntries[i].mPass));
            for (size_t j = i + 1u; j < mCount; ++j) {
                mEntries[j - 1u] = mEntries[j];
            }
            --mCount;
            scrubMem(mEntries[mCount].mPass, sizeof(mEntries[mCount].mPass));
            mEntries[mCount] = NetworkRecord{};
            return true;
        }
    }
    return false;
}

bool CredentialTable::pin(const char* ssid, bool pinned) FL_NO_EXCEPT {
    if (!ssid || ssid[0] == '\0') return false;
    for (size_t i = 0u; i < mCount; ++i) {
        if (fl::strcmp(mEntries[i].mSsid, ssid) == 0) {
            mEntries[i].mPinned = pinned;
            return true;
        }
    }
    return false;
}

bool CredentialTable::markConnected(const char* ssid) FL_NO_EXCEPT {
    if (!ssid || ssid[0] == '\0') return false;
    bool found = false;
    for (size_t i = 0u; i < mCount; ++i) {
        if (fl::strcmp(mEntries[i].mSsid, ssid) == 0) {
            mEntries[i].mLastGood = true;
            mEntries[i].mConsecutiveFailures = 0u;
            mEntries[i].mAuthFailed = false;
            mEntries[i].mHasBackoff = false;
            mEntries[i].mBackoffStartedMs = 0u;
            mEntries[i].mBackoffDurationMs = 0u;
            found = true;
        } else {
            mEntries[i].mLastGood = false;
        }
    }
    return found;
}

void CredentialTable::recordFailure(const char* ssid, bool auth_failed, u32 now_ms,
                                    u32 base_ms, u32 max_ms) FL_NO_EXCEPT {
    if (!ssid || ssid[0] == '\0') return;
    if (base_ms == 0u) base_ms = 10000u;
    if (max_ms < base_ms) max_ms = base_ms;

    for (size_t i = 0u; i < mCount; ++i) {
        if (fl::strcmp(mEntries[i].mSsid, ssid) == 0) {
            NetworkRecord& rec = mEntries[i];
            if (rec.mConsecutiveFailures < 10u) {
                ++rec.mConsecutiveFailures;
            }
            if (auth_failed) {
                rec.mAuthFailed = true;
            }
            // Truncated binary exponential backoff: base * 2^(min(fail-1, 5)), capped at max_ms
            const u32 shift = (rec.mConsecutiveFailures > 1u)
                                  ? ((rec.mConsecutiveFailures - 1u) < 5u
                                         ? static_cast<u32>(rec.mConsecutiveFailures - 1u)
                                         : 5u)
                                  : 0u;
            u32 delay = base_ms << shift;
            if (delay > max_ms || delay < base_ms) {
                delay = max_ms;
            }
            // Small deterministic jitter (0..15%) keyed by SSID + attempt count
            const u32 jitter_pct = (hashSsidSmall(ssid) + rec.mConsecutiveFailures) & 0x0Fu;
            const u32 jitter = (delay * jitter_pct) / 100u;
            u32 total = delay + jitter;
            if (total > max_ms) total = max_ms;
            rec.mHasBackoff = (total > 0u);
            rec.mBackoffStartedMs = now_ms;
            rec.mBackoffDurationMs = total;
            return;
        }
    }
}

void CredentialTable::clearBackoff(const char* ssid) FL_NO_EXCEPT {
    if (!ssid || ssid[0] == '\0') return;
    for (size_t i = 0u; i < mCount; ++i) {
        if (fl::strcmp(mEntries[i].mSsid, ssid) == 0) {
            mEntries[i].mConsecutiveFailures = 0u;
            mEntries[i].mAuthFailed = false;
            mEntries[i].mHasBackoff = false;
            mEntries[i].mBackoffStartedMs = 0u;
            mEntries[i].mBackoffDurationMs = 0u;
            return;
        }
    }
}

void CredentialTable::expireBackoffs(u32 now_ms) FL_NO_EXCEPT {
    for (size_t i = 0u; i < mCount; ++i) {
        NetworkRecord& rec = mEntries[i];
        if (rec.mHasBackoff &&
            static_cast<u32>(now_ms - rec.mBackoffStartedMs) >= rec.mBackoffDurationMs) {
            rec.mHasBackoff = false;
            rec.mBackoffStartedMs = 0u;
            rec.mBackoffDurationMs = 0u;
        }
    }
}

void CredentialTable::onScanObserved(const char* ssid, i8 rssi, u32 now_ms) FL_NO_EXCEPT {
    (void)now_ms;
    if (!ssid || ssid[0] == '\0') return;
    for (size_t i = 0u; i < mCount; ++i) {
        if (fl::strcmp(mEntries[i].mSsid, ssid) == 0) {
            mEntries[i].mLastSeenRssi = rssi;
            mEntries[i].mHasScanRssi = true;
            // Anti-wedge fast recovery: if AP was absent (not auth-failed) and
            // reappears strongly on air, clear backoff immediately.
            if (!mEntries[i].mAuthFailed && mEntries[i].mHasBackoff &&
                rssi >= kFastRecoveryMinRssi) {
                mEntries[i].mHasBackoff = false;
                mEntries[i].mBackoffStartedMs = 0u;
                mEntries[i].mBackoffDurationMs = 0u;
                mEntries[i].mConsecutiveFailures = 0u;
            }
            return;
        }
    }
}

const NetworkRecord* CredentialTable::find(const char* ssid) const FL_NO_EXCEPT {
    if (!ssid || ssid[0] == '\0') return nullptr;
    for (size_t i = 0u; i < mCount; ++i) {
        if (fl::strcmp(mEntries[i].mSsid, ssid) == 0) {
            return &mEntries[i];
        }
    }
    return nullptr;
}

bool CredentialTable::isBackedOff(const NetworkRecord& rec, u32 now_ms) const FL_NO_EXCEPT {
    if (!rec.mHasBackoff || rec.mConsecutiveFailures == 0u || rec.mBackoffDurationMs == 0u) {
        return false;
    }
    return static_cast<u32>(now_ms - rec.mBackoffStartedMs) < rec.mBackoffDurationMs;
}

bool CredentialTable::hasHigherPriorityThan(const char* ssid) const FL_NO_EXCEPT {
    const NetworkRecord* cur = find(ssid);
    if (!cur) return mCount > 0u;
    for (size_t i = 0u; i < mCount; ++i) {
        if (mEntries[i].mPriority > cur->mPriority) {
            return true;
        }
    }
    return false;
}

bool CredentialTable::selectFailoverCandidate(u32 now_ms, fl::span<const ScanEntry> scan,
                                              NetworkRecord& out) const FL_NO_EXCEPT {
    // Pass 1: Prefer non-backed-off saved networks actually visible in `scan`
    //         (ordered by priority DESC, then RSSI DESC)
    bool found = false;
    u8 best_prio = 0u;
    i8 best_rssi = -128;
    for (size_t i = 0u; i < mCount; ++i) {
        const NetworkRecord& rec = mEntries[i];
        if (isBackedOff(rec, now_ms)) continue;
        for (size_t s = 0u; s < scan.size(); ++s) {
            if (fl::strcmp(rec.mSsid, scan[s].mSsid) == 0) {
                if (!found || rec.mPriority > best_prio ||
                    (rec.mPriority == best_prio && scan[s].mRssi > best_rssi)) {
                    found = true;
                    best_prio = rec.mPriority;
                    best_rssi = scan[s].mRssi;
                    out = rec;
                    out.mLastSeenRssi = scan[s].mRssi;
                    out.mHasScanRssi = true;
                }
                break;
            }
        }
    }
    if (found) return true;

    // Pass 2: Fallback to unscanned non-backed-off saved networks (hidden SSIDs or
    //         before first scan completes), preferring `mLastGood` then priority DESC.
    bool best_last_good = false;
    best_prio = 0u;
    for (size_t i = 0u; i < mCount; ++i) {
        const NetworkRecord& rec = mEntries[i];
        if (isBackedOff(rec, now_ms)) continue;
        const bool better =
            !found ||
            (rec.mLastGood && !best_last_good) ||
            (rec.mLastGood == best_last_good && rec.mPriority > best_prio);
        if (better) {
            found = true;
            best_last_good = rec.mLastGood;
            best_prio = rec.mPriority;
            out = rec;
        }
    }
    return found;
}

bool CredentialTable::selectAlternateCandidate(const char* exclude_ssid, u32 now_ms,
                                               fl::span<const ScanEntry> scan,
                                               NetworkRecord& out) const FL_NO_EXCEPT {
    // Pass 1: Prefer visible scanned saved SSIDs != exclude_ssid (priority DESC, RSSI DESC)
    bool found = false;
    u8 best_prio = 0u;
    i8 best_rssi = -128;
    for (size_t i = 0u; i < mCount; ++i) {
        const NetworkRecord& rec = mEntries[i];
        if (exclude_ssid && exclude_ssid[0] != '\0' &&
            fl::strcmp(rec.mSsid, exclude_ssid) == 0) {
            continue;
        }
        if (isBackedOff(rec, now_ms)) continue;
        for (size_t s = 0u; s < scan.size(); ++s) {
            if (fl::strcmp(rec.mSsid, scan[s].mSsid) == 0) {
                if (!found || rec.mPriority > best_prio ||
                    (rec.mPriority == best_prio && scan[s].mRssi > best_rssi)) {
                    found = true;
                    best_prio = rec.mPriority;
                    best_rssi = scan[s].mRssi;
                    out = rec;
                    out.mLastSeenRssi = scan[s].mRssi;
                    out.mHasScanRssi = true;
                }
                break;
            }
        }
    }
    if (found) return true;

    // Pass 2: Fallback to any unscanned non-backed-off saved SSID != exclude_ssid
    best_prio = 0u;
    for (size_t i = 0u; i < mCount; ++i) {
        const NetworkRecord& rec = mEntries[i];
        if (exclude_ssid && exclude_ssid[0] != '\0' &&
            fl::strcmp(rec.mSsid, exclude_ssid) == 0) {
            continue;
        }
        if (isBackedOff(rec, now_ms)) continue;
        if (!found || rec.mPriority > best_prio) {
            found = true;
            best_prio = rec.mPriority;
            out = rec;
        }
    }
    return found;
}

size_t CredentialTable::copyInfo(fl::span<SavedNetworkInfo> out,
                                 u32 now_ms) const FL_NO_EXCEPT {
    if (out.empty()) return 0u;
    const size_t n = mCount < out.size() ? mCount : out.size();
    for (size_t i = 0u; i < n; ++i) {
        SavedNetworkInfo info;
        copyStr(info.mSsid, sizeof(info.mSsid), mEntries[i].mSsid);
        info.mPriority = mEntries[i].mPriority;
        info.mLastGood = mEntries[i].mLastGood;
        info.mPinned = mEntries[i].mPinned;
        info.mBackedOff = isBackedOff(mEntries[i], now_ms);
        info.mConsecutiveFailures = mEntries[i].mConsecutiveFailures;
        info.mLastSeenRssi = mEntries[i].mLastSeenRssi;
        out[i] = info;
    }
    return n;
}

size_t CredentialTable::encodeBlob(fl::span<u8> out) const FL_NO_EXCEPT {
    // Format: [4B magic][1B version][1B count][2B reserved]
    //         + count * ([33B ssid][65B pass][1B priority][1B flags])
    //         + [4B CRC32]
    constexpr size_t kHdrSize = 8u;
    constexpr size_t kEntrySize = 100u;
    const size_t total = kHdrSize + mCount * kEntrySize + 4u;
    if (out.size() < total) return 0u;

    fl::memset(out.data(), 0, total);
    writeU32Le(out.data(), kCredBlobMagic);
    out[4] = kCredBlobVersion;
    out[5] = static_cast<u8>(mCount);
    out[6] = 0u;
    out[7] = 0u;

    size_t off = kHdrSize;
    for (size_t i = 0u; i < mCount; ++i) {
        fl::memcpy(out.data() + off, mEntries[i].mSsid, 33u);
        fl::memcpy(out.data() + off + 33u, mEntries[i].mPass, 65u);
        out[off + 98u] = mEntries[i].mPriority;
        u8 flags = 0u;
        if (mEntries[i].mLastGood) flags |= kCredFlagLastGood;
        if (mEntries[i].mPinned) flags |= kCredFlagPinned;
        if (mEntries[i].mNoShare) flags |= kCredFlagNoShare;
        out[off + 99u] = flags;
        off += kEntrySize;
    }
    const u32 crc = crc32Compute(fl::span<const u8>(out.data(), off));
    writeU32Le(out.data() + off, crc);
    return total;
}

bool CredentialTable::decodeBlob(fl::span<const u8> blob) FL_NO_EXCEPT {
    constexpr size_t kHdrSize = 8u;
    constexpr size_t kEntrySize = 100u;
    if (blob.size() < kHdrSize + 4u) return false;
    if (readU32Le(blob.data()) != kCredBlobMagic) return false;
    const u8 ver = blob[4];
    if (ver != kCredBlobVersionV1 && ver != kCredBlobVersion) return false;
    const size_t n = blob[5];
    if (n > kMaxSavedNetworks) return false;
    const size_t expected = kHdrSize + n * kEntrySize + 4u;
    if (blob.size() != expected) return false;

    const u32 stored_crc = readU32Le(blob.data() + expected - 4u);
    const u32 calc_crc = crc32Compute(fl::span<const u8>(blob.data(), expected - 4u));
    if (stored_crc != calc_crc) return false;

    clear();
    size_t off = kHdrSize;
    for (size_t i = 0u; i < n; ++i) {
        char ssid[33] = {};
        char pass[65] = {};
        fl::memcpy(ssid, blob.data() + off, 32u);
        ssid[32] = '\0';
        fl::memcpy(pass, blob.data() + off + 33u, 64u);
        pass[64] = '\0';
        const u8 prio = blob[off + 98u];
        const u8 flags = blob[off + 99u];
        const bool last_good = (flags & kCredFlagLastGood) != 0u;
        const bool pinned = (ver >= kCredBlobVersion) && ((flags & kCredFlagPinned) != 0u);
        if (upsert(ssid, pass, prio, last_good)) {
            if (pinned) pin(ssid, true);
            if ((flags & kCredFlagNoShare) != 0u) setShareAllowed(ssid, false);
        }
        scrubMem(pass, sizeof(pass));
        off += kEntrySize;
    }
    return true;
}

// ---------------------------------------------------------------------------
// LinkHealthWatchdog (Anti-Wedge L3 / Zombie-Connected Escalation Engine)
// ---------------------------------------------------------------------------

bool LinkHealthWatchdog::isZombie() const FL_NO_EXCEPT {
    return mEscalationLevel > 0u;
}

u8 LinkHealthWatchdog::escalationLevel() const FL_NO_EXCEPT {
    return mEscalationLevel;
}

u8 LinkHealthWatchdog::consecutiveFailures() const FL_NO_EXCEPT {
    return mConsecutiveFailures;
}

void LinkHealthWatchdog::reset() FL_NO_EXCEPT {
    mFirstFailureMs = 0u;
    mLastEscalationMs = 0u;
    mConsecutiveFailures = 0u;
    mEscalationLevel = 0u;
    mOnline = false;
    mHasFailureWindow = false;
    mHasEscalated = false;
}

void LinkHealthWatchdog::onOnline(u32 now_ms) FL_NO_EXCEPT {
    (void)now_ms;
    mOnline = true;
    // Keep mEscalationLevel across brief Level 1/2 reconnects so a chronically
    // zombie AP still escalates cleanly to Level 2 -> Level 3; clear only on a
    // verified healthy L3 report!
    mConsecutiveFailures = 0u;
    mHasFailureWindow = false;
}

void LinkHealthWatchdog::onOffline() FL_NO_EXCEPT {
    mOnline = false;
    mConsecutiveFailures = 0u;
    mHasFailureWindow = false;
}

void LinkHealthWatchdog::reportHealth(bool healthy, u32 now_ms) FL_NO_EXCEPT {
    if (!mOnline) return;
    if (healthy) {
        mConsecutiveFailures = 0u;
        mEscalationLevel = 0u;
        mHasFailureWindow = false;
        mHasEscalated = false;
        return;
    }
    if (!mHasFailureWindow) {
        mFirstFailureMs = now_ms;
        mHasFailureWindow = true;
    }
    if (mConsecutiveFailures < 255u) {
        ++mConsecutiveFailures;
    }
}

HealthAction LinkHealthWatchdog::evaluate(u32 now_ms, bool wifi_connected, bool inhibited,
                                          const Options& opts) FL_NO_EXCEPT {
    if (!wifi_connected || !mOnline || inhibited || opts.zombie_timeout_ms == 0u) {
        return HealthAction::NONE;
    }
    if (!mHasFailureWindow) {
        return HealthAction::NONE;
    }
    const u8 min_fails = (opts.zombie_fail_threshold == 0u) ? 1u : opts.zombie_fail_threshold;
    if (mConsecutiveFailures < min_fails && mEscalationLevel == 0u) {
        return HealthAction::NONE;
    }
    if (mEscalationLevel == 0u) {
        if (static_cast<u32>(now_ms - mFirstFailureMs) < opts.zombie_timeout_ms) {
            return HealthAction::NONE;
        }
    } else if (mHasEscalated) {
        const u32 cooldown = (opts.health_escalation_cooldown_ms == 0u)
                                 ? 60000u
                                 : opts.health_escalation_cooldown_ms;
        if (static_cast<u32>(now_ms - mLastEscalationMs) < cooldown) {
            return HealthAction::NONE;
        }
    }

    mLastEscalationMs = now_ms;
    mHasEscalated = true;
    if (mEscalationLevel < 3u) {
        ++mEscalationLevel;
    }
    if (mEscalationLevel == 1u) {
        return HealthAction::SOFT_RECONNECT;
    }
    if (mEscalationLevel == 2u) {
        return HealthAction::RADIO_CYCLE_FAILOVER;
    }
    return HealthAction::OPEN_PORTAL_SOS;
}

// ---------------------------------------------------------------------------
// RoamController (EWMA + Dwell + 3GPP Event A3 Hysteresis/TTT + Flap Budget)
// ---------------------------------------------------------------------------

void RoamController::reset() FL_NO_EXCEPT {
    mConnectedSinceMs = 0u;
    mEwmaRssiQ4 = 0;
    mHasEwma = false;
    mTttSsid[0] = '\0';
    mTttCount = 0u;
    mSwitchHistoryCount = 0u;
}

void RoamController::onConnected(const char* ssid, i8 initial_rssi, u32 now_ms) FL_NO_EXCEPT {
    (void)ssid;
    mConnectedSinceMs = now_ms;
    mEwmaRssiQ4 = static_cast<i16>(static_cast<i32>(initial_rssi) * 16);
    mHasEwma = (initial_rssi != 0);
    mTttSsid[0] = '\0';
    mTttCount = 0u;
}

void RoamController::onDisconnected() FL_NO_EXCEPT {
    mHasEwma = false;
    mTttSsid[0] = '\0';
    mTttCount = 0u;
}

void RoamController::updateCurrentRssi(i8 rssi) FL_NO_EXCEPT {
    if (rssi == 0) return;
    const i16 sample_q4 = static_cast<i16>(static_cast<i32>(rssi) * 16);
    if (!mHasEwma) {
        mEwmaRssiQ4 = sample_q4;
        mHasEwma = true;
    } else {
        // EWMA alpha = 0.25: (3 * prev + sample) / 4
        mEwmaRssiQ4 = static_cast<i16>((static_cast<i32>(mEwmaRssiQ4) * 3 + sample_q4) / 4);
    }
}

i8 RoamController::ewmaRssi() const FL_NO_EXCEPT {
    if (!mHasEwma) return 0;
    return static_cast<i8>(mEwmaRssiQ4 / 16);
}

void RoamController::recordSwitch(u32 now_ms) FL_NO_EXCEPT {
    if (mSwitchHistoryCount < kMaxSwitchHistory) {
        mSwitchHistoryMs[mSwitchHistoryCount++] = now_ms;
    } else {
        for (size_t i = 1u; i < kMaxSwitchHistory; ++i) {
            mSwitchHistoryMs[i - 1u] = mSwitchHistoryMs[i];
        }
        mSwitchHistoryMs[kMaxSwitchHistory - 1u] = now_ms;
    }
}

void RoamController::setInhibited(bool inhibited) FL_NO_EXCEPT {
    mInhibited = inhibited;
    if (inhibited) {
        mTttSsid[0] = '\0';
        mTttCount = 0u;
    }
}

bool RoamController::isFlapBudgetExhausted(u32 now_ms, u8 max_switches,
                                           u32 window_ms) FL_NO_EXCEPT {
    // Discard expired timestamps before the millisecond clock can wrap.
    size_t recent = 0u;
    for (size_t i = 0u; i < mSwitchHistoryCount; ++i) {
        if (static_cast<u32>(now_ms - mSwitchHistoryMs[i]) < window_ms) {
            mSwitchHistoryMs[recent++] = mSwitchHistoryMs[i];
        }
    }
    mSwitchHistoryCount = recent;
    return recent >= max_switches || recent == kMaxSwitchHistory;
}

bool RoamController::evaluateProactiveSwitch(const CredentialTable& table,
                                             const char* current_ssid,
                                             fl::span<const ScanEntry> scan,
                                             u32 now_ms,
                                             const Options& opts,
                                             NetworkRecord& out_target) FL_NO_EXCEPT {
    // Hard anti-wedge Gate 1: external inhibit (e.g. Link OTA or active portal)
    if (mInhibited || !opts.enable_multi_wifi || !current_ssid || current_ssid[0] == '\0') {
        mTttSsid[0] = '\0';
        mTttCount = 0u;
        return false;
    }

    // Hard anti-wedge Gate 2: minimum dwell time on current working connection
    if (static_cast<u32>(now_ms - mConnectedSinceMs) < opts.min_dwell_ms) {
        mTttSsid[0] = '\0';
        mTttCount = 0u;
        return false;
    }

    // Hard anti-wedge Gate 3: sliding-window anti-flap circuit breaker
    if (isFlapBudgetExhausted(now_ms, opts.max_switches_per_window, opts.switch_window_ms)) {
        mTttSsid[0] = '\0';
        mTttCount = 0u;
        return false;
    }

    const NetworkRecord* cur_rec = table.find(current_ssid);
    const u8 cur_prio = cur_rec ? cur_rec->mPriority : 100u;
    const i8 cur_rssi = ewmaRssi();

    bool found = false;
    NetworkRecord best;
    i8 best_rssi = -128;

    for (size_t i = 0u; i < table.count(); ++i) {
        const NetworkRecord& rec = table.data()[i];
        if (fl::strcmp(rec.mSsid, current_ssid) == 0) continue;
        if (table.isBackedOff(rec, now_ms)) continue;

        // Candidate must be visibly heard in this scan
        i8 cand_rssi = -128;
        bool visible = false;
        for (size_t s = 0u; s < scan.size(); ++s) {
            if (fl::strcmp(rec.mSsid, scan[s].mSsid) == 0) {
                cand_rssi = scan[s].mRssi;
                visible = true;
                break;
            }
        }
        if (!visible) continue;

        // Candidate must clear absolute RSSI promotion floor (never jump to marginal AP)
        if (cand_rssi < opts.promote_min_rssi_dbm) continue;

        bool qualifies = false;
        if (rec.mPriority > cur_prio) {
            // Preferential promotion: strictly higher priority AP is healthy & audible
            qualifies = true;
        } else if (rec.mPriority == cur_prio) {
            // Equal priority: Cisco/Aruba sticky floor + 3GPP Event A3 RSSI hysteresis margin
            if (mHasEwma && cur_rssi < opts.sticky_rssi_dbm &&
                static_cast<i32>(cand_rssi) >=
                    static_cast<i32>(cur_rssi) + static_cast<i32>(opts.rssi_hysteresis_dbm)) {
                qualifies = true;
            }
        }
        // Never proactively downgrade to a strictly lower-priority AP while current link is up

        if (qualifies) {
            if (!found || rec.mPriority > best.mPriority ||
                (rec.mPriority == best.mPriority && cand_rssi > best_rssi)) {
                found = true;
                best = rec;
                best.mLastSeenRssi = cand_rssi;
                best.mHasScanRssi = true;
                best_rssi = cand_rssi;
            }
        }
    }

    if (!found) {
        mTttSsid[0] = '\0';
        mTttCount = 0u;
        return false;
    }

    // 3GPP Event A3 Time-to-Trigger: must hold for `roam_ttt_scans` consecutive scans
    if (fl::strcmp(mTttSsid, best.mSsid) == 0) {
        ++mTttCount;
    } else {
        copyStr(mTttSsid, sizeof(mTttSsid), best.mSsid);
        mTttCount = 1u;
    }

    const u8 required = (opts.roam_ttt_scans == 0u) ? 1u : opts.roam_ttt_scans;
    if (mTttCount >= required) {
        mTttSsid[0] = '\0';
        mTttCount = 0u;
        out_target = best;
        return true;
    }
    return false;
}

// ---------------------------------------------------------------------------
// PeerTable
// ---------------------------------------------------------------------------

void PeerTable::clear() FL_NO_EXCEPT {
    for (size_t i = 0u; i < kMaxPeers; ++i) {
        mPeers[i] = PeerInfo{};
    }
    mCount = 0u;
    mShareGeneration = 0u;
}

void PeerTable::upsertOnlinePeer(const char* name, const char* ip, i8 rssi, u32 now_ms) FL_NO_EXCEPT {
    if (!name || name[0] == '\0') return;
    size_t idx = mCount;
    for (size_t i = 0u; i < mCount; ++i) {
        if (fl::strcmp(mPeers[i].mName, name) == 0 ||
            (!mPeers[i].mNeedsWifi && ip && ip[0] != '\0' &&
             fl::strcmp(mPeers[i].mIp, ip) == 0)) {
            idx = i;
            break;
        }
    }
    if (idx >= kMaxPeers) {
        idx = 0u;
        u32 oldest_age = 0u;
        for (size_t i = 0u; i < mCount; ++i) {
            const u32 age = static_cast<u32>(now_ms - mPeers[i].mLastSeenMs);
            if (age >= oldest_age) {
                oldest_age = age;
                idx = i;
            }
        }
    } else if (idx == mCount) {
        mPeers[idx] = PeerInfo{};
        ++mCount;
    }
    PeerInfo& p = mPeers[idx];
    copyStr(p.mName, sizeof(p.mName), name);
    p.mApSsid[0] = '\0';
    copyStr(p.mIp, sizeof(p.mIp), ip);
    p.mRssi = rssi;
    p.mNeedsWifi = false;
    p.mLastSeenMs = now_ms;
}

void PeerTable::upsertSetupPeer(const char* name, const char* ap_ssid, i8 rssi, u32 now_ms) FL_NO_EXCEPT {
    if (!name || name[0] == '\0' || !ap_ssid || ap_ssid[0] == '\0') return;
    size_t idx = mCount;
    for (size_t i = 0u; i < mCount; ++i) {
        if (fl::strcmp(mPeers[i].mName, name) == 0 ||
            (mPeers[i].mApSsid[0] != '\0' && fl::strcmp(mPeers[i].mApSsid, ap_ssid) == 0)) {
            idx = i;
            break;
        }
    }
    if (idx >= kMaxPeers) {
        idx = 0u;
        u32 oldest_age = 0u;
        for (size_t i = 0u; i < mCount; ++i) {
            const u32 age = static_cast<u32>(now_ms - mPeers[i].mLastSeenMs);
            if (age >= oldest_age) {
                oldest_age = age;
                idx = i;
            }
        }
        mPeers[idx] = PeerInfo{};
    } else if (idx == mCount) {
        mPeers[idx] = PeerInfo{};
        ++mCount;
    }
    PeerInfo& p = mPeers[idx];
    copyStr(p.mName, sizeof(p.mName), name);
    copyStr(p.mApSsid, sizeof(p.mApSsid), ap_ssid);
    p.mIp[0] = '\0';
    p.mRssi = rssi;
    p.mNeedsWifi = true;
    p.mLastSeenMs = now_ms;
}

void PeerTable::markShared(const char* ap_ssid, u32 generation) FL_NO_EXCEPT {
    if (!ap_ssid || ap_ssid[0] == '\0') return;
    if (generation != mShareGeneration) {
        resetSharedForGeneration(generation);
    }
    for (size_t i = 0u; i < mCount; ++i) {
        if (fl::strcmp(mPeers[i].mApSsid, ap_ssid) == 0) {
            mPeers[i].mShared = true;
            return;
        }
    }
}

void PeerTable::resetSharedForGeneration(u32 generation) FL_NO_EXCEPT {
    mShareGeneration = generation;
    for (size_t i = 0u; i < mCount; ++i) {
        mPeers[i].mShared = false;
    }
}

void PeerTable::pruneExpired(u32 now_ms, u32 max_age_ms) FL_NO_EXCEPT {
    size_t write = 0u;
    for (size_t i = 0u; i < mCount; ++i) {
        if (static_cast<u32>(now_ms - mPeers[i].mLastSeenMs) <= max_age_ms) {
            if (write != i) {
                mPeers[write] = mPeers[i];
            }
            ++write;
        }
    }
    for (size_t i = write; i < mCount; ++i) {
        mPeers[i] = PeerInfo{};
    }
    mCount = write;
}

bool PeerTable::nextUnsharedSetupPeer(PeerInfo& out) const FL_NO_EXCEPT {
    bool found = false;
    i8 best_rssi = -128;
    for (size_t i = 0u; i < mCount; ++i) {
        const PeerInfo& p = mPeers[i];
        if (!p.mNeedsWifi || p.mShared || p.mApSsid[0] == '\0') continue;
        if (!found || p.mRssi > best_rssi) {
            best_rssi = p.mRssi;
            out = p;
            found = true;
        }
    }
    return found;
}

u8 PeerTable::countNeedingWifi() const FL_NO_EXCEPT {
    u8 n = 0u;
    for (size_t i = 0u; i < mCount; ++i) {
        if (mPeers[i].mNeedsWifi) ++n;
    }
    return n;
}

u8 PeerTable::countShared() const FL_NO_EXCEPT {
    u8 n = 0u;
    for (size_t i = 0u; i < mCount; ++i) {
        if (mPeers[i].mShared) ++n;
    }
    return n;
}

size_t PeerTable::copyTo(fl::span<PeerInfo> out) const FL_NO_EXCEPT {
    if (out.empty()) return 0u;
    const size_t n = mCount < out.size() ? mCount : out.size();
    for (size_t i = 0u; i < n; ++i) {
        out[i] = mPeers[i];
    }
    return n;
}

// ---------------------------------------------------------------------------
// SSID Convention: FastLED-<Name>-Setup
// ---------------------------------------------------------------------------

void sanitizeDeviceName(const char* raw_name, char* out, size_t cap) FL_NO_EXCEPT {
    if (!out || cap == 0u) return;
    const size_t max_len = (cap - 1u) < 18u ? (cap - 1u) : 18u;
    size_t w = 0u;
    if (raw_name) {
        for (const char* p = raw_name; *p != '\0' && w < max_len; ++p) {
            const char c = *p;
            const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                            (c >= '0' && c <= '9') || c == '-' || c == '_';
            if (ok) {
                out[w++] = c;
            } else if (c == ' ' && w > 0u && out[w - 1u] != '-') {
                out[w++] = '-';
            }
        }
    }
    while (w > 0u && (out[w - 1u] == '-' || out[w - 1u] == '_')) {
        --w;
    }
    if (w == 0u) {
        copyStr(out, cap, "Node");
        return;
    }
    out[w] = '\0';
}

size_t formatSetupApSsid(const char* device_name, char* out, size_t cap) FL_NO_EXCEPT {
    if (!out || cap == 0u) return 0u;
    char clean[25] = {};
    sanitizeDeviceName(device_name, clean, sizeof(clean));
    StrWriter w(out, cap);
    w.appendStr(kSetupSsidPrefix);
    w.appendStr(clean);
    w.appendStr(kSetupSsidSuffix);
    return w.len();
}

bool parseSetupApSsid(const char* ssid, char* name_out, size_t name_cap) FL_NO_EXCEPT {
    if (name_out && name_cap > 0u) name_out[0] = '\0';
    if (!ssid) return false;
    const size_t len = fl::strlen(ssid);
    const size_t pre_len = fl::strlen(kSetupSsidPrefix);
    const size_t suf_len = fl::strlen(kSetupSsidSuffix);
    if (len <= pre_len + suf_len || len > kMaxSsidLen) return false;
    if (fl::memcmp(ssid, kSetupSsidPrefix, pre_len) != 0) return false;
    if (fl::memcmp(ssid + (len - suf_len), kSetupSsidSuffix, suf_len) != 0) return false;
    const size_t mid_len = len - pre_len - suf_len;
    if (mid_len == 0u) return false;
    bool has_alnum = false;
    for (size_t i = 0u; i < mid_len; ++i) {
        const char ch = ssid[pre_len + i];
        if ((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9')) {
            has_alnum = true;
            break;
        }
    }
    if (!has_alnum) return false;
    if (name_out && name_cap > 0u) {
        const size_t c = mid_len < (name_cap - 1u) ? mid_len : (name_cap - 1u);
        fl::memcpy(name_out, ssid + pre_len, c);
        name_out[c] = '\0';
    }
    return true;
}

bool isSelfSetupAp(const char* ssid, const char* own_ap_ssid) FL_NO_EXCEPT {
    if (!ssid || !own_ap_ssid || ssid[0] == '\0' || own_ap_ssid[0] == '\0') return false;
    return fl::strcmp(ssid, own_ap_ssid) == 0;
}

// ---------------------------------------------------------------------------
// RFC 1035 Captive-Portal DNS Responder
// ---------------------------------------------------------------------------

size_t buildCaptiveDnsResponse(fl::span<const u8> query, u32 ipv4_be,
                               fl::span<u8> out) FL_NO_EXCEPT {
    if (out.empty() || query.size() < 17u) return 0u;
    if ((query[2] & 0x80u) != 0u) return 0u;
    const u16 qdcount = static_cast<u16>((static_cast<u16>(query[4]) << 8) | query[5]);
    if (qdcount == 0u) return 0u;

    size_t pos = 12u;
    while (pos < query.size()) {
        const u8 label_len = query[pos++];
        if (label_len == 0u) break;
        if ((label_len & 0xC0u) != 0u) {
            if (pos >= query.size()) return 0u;
            ++pos;
            break;
        }
        if (pos + label_len > query.size()) return 0u;
        pos += label_len;
    }
    if (pos + 4u > query.size()) return 0u;
    const size_t question_end = pos + 4u;
    const size_t resp_len = question_end + 16u;
    if (resp_len > out.size()) return 0u;

    fl::memcpy(out.data(), query.data(), question_end);
    out[2] = static_cast<u8>(0x84u | (query[2] & 0x01u));
    out[3] = 0x00u;
    out[4] = 0x00u;
    out[5] = 0x01u;
    out[6] = 0x00u;
    out[7] = 0x01u;
    out[8] = 0x00u;
    out[9] = 0x00u;
    out[10] = 0x00u;
    out[11] = 0x00u;

    size_t w = question_end;
    out[w++] = 0xC0u;
    out[w++] = 0x0Cu;
    out[w++] = 0x00u;
    out[w++] = 0x01u;
    out[w++] = 0x00u;
    out[w++] = 0x01u;
    out[w++] = 0x00u;
    out[w++] = 0x00u;
    out[w++] = 0x00u;
    out[w++] = 0x3Cu;
    out[w++] = 0x00u;
    out[w++] = 0x04u;
    out[w++] = static_cast<u8>((ipv4_be >> 24) & 0xFFu);
    out[w++] = static_cast<u8>((ipv4_be >> 16) & 0xFFu);
    out[w++] = static_cast<u8>((ipv4_be >> 8) & 0xFFu);
    out[w++] = static_cast<u8>(ipv4_be & 0xFFu);
    return w;
}

// ---------------------------------------------------------------------------
// Minimal HTTP/1.1 Parser & Captive Probe Detector
// ---------------------------------------------------------------------------

bool parseHttpRequest(fl::span<const char> raw_buf, HttpRequest& out) FL_NO_EXCEPT {
    out = HttpRequest{};
    const char* buf = raw_buf.data();
    const size_t len = raw_buf.size();
    if (!buf || len < 14u) return false;

    size_t hdr_end = 0u;
    for (size_t i = 0u; i + 3u < len; ++i) {
        if (buf[i] == '\r' && buf[i + 1u] == '\n' &&
            buf[i + 2u] == '\r' && buf[i + 3u] == '\n') {
            hdr_end = i + 4u;
            break;
        }
    }
    if (hdr_end == 0u) return false;
    out.mHeaderEnd = hdr_end;
    out.mHeadersComplete = true;

    size_t line_end = 0u;
    while (line_end < hdr_end && buf[line_end] != '\r' && buf[line_end] != '\n') {
        ++line_end;
    }
    size_t sp1 = 0u;
    while (sp1 < line_end && buf[sp1] != ' ') ++sp1;
    if (sp1 == 0u || sp1 >= sizeof(out.mMethod) || sp1 + 1u >= line_end) return false;
    fl::memcpy(out.mMethod, buf, sp1);
    out.mMethod[sp1] = '\0';

    size_t p_start = sp1 + 1u;
    size_t sp2 = p_start;
    while (sp2 < line_end && buf[sp2] != ' ' && buf[sp2] != '?') ++sp2;
    const size_t plen = sp2 - p_start;
    if (plen == 0u) return false;
    const size_t pcpy = plen < (sizeof(out.mPath) - 1u) ? plen : (sizeof(out.mPath) - 1u);
    fl::memcpy(out.mPath, buf + p_start, pcpy);
    out.mPath[pcpy] = '\0';

    if (sp2 < line_end && buf[sp2] == '?') {
        const size_t q_start = sp2 + 1u;
        size_t q_end = q_start;
        while (q_end < line_end && buf[q_end] != ' ') ++q_end;
        const size_t qlen = q_end - q_start;
        const size_t qcpy = qlen < (sizeof(out.mQuery) - 1u) ? qlen : (sizeof(out.mQuery) - 1u);
        if (qcpy > 0u) {
            fl::memcpy(out.mQuery, buf + q_start, qcpy);
            out.mQuery[qcpy] = '\0';
        }
    }

    size_t pos = line_end;
    while (pos < hdr_end) {
        while (pos < hdr_end && (buf[pos] == '\r' || buf[pos] == '\n')) ++pos;
        if (pos >= hdr_end) break;
        size_t eol = pos;
        while (eol < hdr_end && buf[eol] != '\r' && buf[eol] != '\n') ++eol;
        const size_t l = eol - pos;
        if (startsWithNoCase(buf + pos, l, "content-length:")) {
            size_t v = pos + 15u;
            while (v < eol && (buf[v] == ' ' || buf[v] == '\t')) ++v;
            size_t cl = 0u;
            while (v < eol && buf[v] >= '0' && buf[v] <= '9') {
                cl = cl * 10u + static_cast<size_t>(buf[v++] - '0');
                if (cl > 4096u) {
                    cl = 4096u;
                    break;
                }
            }
            out.mContentLength = cl;
        }
        pos = eol;
    }
    return true;
}

bool extractQueryParam(const char* query, const char* key, char* out, size_t cap) FL_NO_EXCEPT {
    if (out && cap > 0u) out[0] = '\0';
    if (!query || !key || key[0] == '\0' || !out || cap <= 1u) return false;
    const size_t klen = fl::strlen(key);
    const char* p = query;
    while (*p != '\0') {
        const char* seg_start = p;
        while (*p != '\0' && *p != '&') ++p;
        const size_t seg_len = static_cast<size_t>(p - seg_start);
        if (seg_len > klen && fl::memcmp(seg_start, key, klen) == 0 && seg_start[klen] == '=') {
            const char* v = seg_start + klen + 1u;
            const size_t vlen = seg_len - klen - 1u;
            size_t w = 0u;
            for (size_t i = 0u; i < vlen && w + 1u < cap; ++i) {
                char c = v[i];
                if (c == '%' && i + 2u < vlen) {
                    const auto hexNib = [](char hc) -> int {
                        if (hc >= '0' && hc <= '9') return hc - '0';
                        if (hc >= 'a' && hc <= 'f') return hc - 'a' + 10;
                        if (hc >= 'A' && hc <= 'F') return hc - 'A' + 10;
                        return -1;
                    };
                    const int hi = hexNib(v[i + 1u]);
                    const int lo = hexNib(v[i + 2u]);
                    if (hi >= 0 && lo >= 0) {
                        c = static_cast<char>((static_cast<u32>(hi) << 4) | static_cast<u32>(lo));
                        i += 2u;
                    }
                }
                if (static_cast<u8>(c) < 0x20u || static_cast<u8>(c) > 0x7Eu) {
                    out[0] = '\0';
                    return false;
                }
                out[w++] = c;
            }
            out[w] = '\0';
            return w > 0u;
        }
        if (*p == '&') ++p;
    }
    return false;
}

// ---------------------------------------------------------------------------
// Lightweight MCU-Universal Rotating-XOR + MurmurHash3 Keyed Hash (Zero Crypto Libs)
// ---------------------------------------------------------------------------

namespace {

inline u8 rotl8(u8 x, u8 shift) FL_NO_EXCEPT {
    const u8 s = shift & 7u;
    return (s == 0u) ? x : static_cast<u8>((static_cast<u32>(x) << s) | (static_cast<u32>(x) >> (8u - s)));
}

/// Streaming rotating-XOR mixer into a 32-byte high-entropy key state,
/// finalized into a 128-bit signature via 4 key-seeded MurmurHash3_x86_32 lanes.
struct XorMurmurState {
    u8 mKey[kFleetKeyBytes];
    u8 mState[kFleetKeyBytes];
    u32 mPos;

    void init(fl::span<const u8, kFleetKeyBytes> key) FL_NO_EXCEPT {
        fl::memcpy(mKey, key.data(), kFleetKeyBytes);
        fl::memcpy(mState, key.data(), kFleetKeyBytes);
        mPos = 0u;
    }

    void update(fl::span<const u8> data) FL_NO_EXCEPT {
        for (size_t i = 0u; i < data.size(); ++i) {
            const u32 slot = mPos & 31u;
            const u8 rot = static_cast<u8>((mPos & 7u) + 1u);
            const u8 mixed = rotl8(static_cast<u8>(mState[slot] ^ data[i]), rot);
            mState[slot] = mixed;
            const u32 cross = (slot + 13u) & 31u;
            mState[cross] = static_cast<u8>(mState[cross] ^ static_cast<u8>(mixed + static_cast<u8>(mPos)));
            ++mPos;
        }
    }

    void updateStr(const char* s) FL_NO_EXCEPT {
        if (!s) return;
        const size_t len = fl::strlen(s);
        if (len > 0u) {
            update(fl::span<const u8>(
                static_cast<const u8*>(static_cast<const void*>(s)), len));
        }
    }

    void finish(fl::span<u8, kPeerProofBytes> out) FL_NO_EXCEPT {
        // Fold total message length into state to prevent length collisions
        mState[0] ^= static_cast<u8>(mPos & 0xFFu);
        mState[1] ^= static_cast<u8>((mPos >> 8) & 0xFFu);
        mState[2] ^= static_cast<u8>((mPos >> 16) & 0xFFu);
        mState[3] ^= static_cast<u8>((mPos >> 24) & 0xFFu);

        // Copy into 4-byte aligned u32 words so MurmurHash3_x86_32 never unaligned-reads
        u32 aligned_state[8];
        fl::memcpy(aligned_state, mState, sizeof(aligned_state));

        static constexpr u32 kLaneMix[4] = {
            0x9E3779B9u, 0x85EBCA6Bu, 0xC2B2AE35u, 0x27D4EB2Fu,
        };
        for (size_t lane = 0u; lane < 4u; ++lane) {
            const u32 k_lo = readU32Le(mKey + lane * 8u);
            const u32 k_hi = readU32Le(mKey + lane * 8u + 4u);
            const u32 seed = k_lo ^ k_hi ^ kLaneMix[lane];
            const u32 h1 = fl::MurmurHash3_x86_32(aligned_state, sizeof(aligned_state), seed);
            u32 fold[2] = {h1, readU32Le(mKey + ((lane + 2u) & 3u) * 8u) ^ mPos};
            const u32 sig = fl::MurmurHash3_x86_32(fold, sizeof(fold), seed ^ 0xA5A55A5Au);
            writeU32Le(out.data() + lane * 4u, sig);
            scrubMem(fold, sizeof(fold));
        }

        scrubMem(aligned_state, sizeof(aligned_state));
        scrubMem(mState, sizeof(mState));
        scrubMem(mKey, sizeof(mKey));
    }
};

}  // namespace

void xorMurmurHash128(fl::span<const u8, kFleetKeyBytes> key,
                      fl::span<const u8> data,
                      fl::span<u8, kPeerProofBytes> out) FL_NO_EXCEPT {
    XorMurmurState ctx;
    ctx.init(key);
    ctx.update(data);
    ctx.finish(out);
}

bool constantTimeEquals(fl::span<const u8> a, fl::span<const u8> b) FL_NO_EXCEPT {
    if (a.size() != b.size()) return false;
    u8 diff = 0u;
    for (size_t i = 0u; i < a.size(); ++i) {
        diff = static_cast<u8>(diff | static_cast<u8>(a[i] ^ b[i]));
    }
    return diff == 0u;
}

bool bytesToLowerHex(fl::span<const u8> bytes, fl::span<char> out_hex) FL_NO_EXCEPT {
    if (out_hex.size() < bytes.size() * 2u + 1u) {
        if (!out_hex.empty()) out_hex[0] = '\0';
        return false;
    }
    static constexpr char kHex[] = "0123456789abcdef";
    for (size_t i = 0u; i < bytes.size(); ++i) {
        out_hex[i * 2u] = kHex[(bytes[i] >> 4) & 0x0Fu];
        out_hex[i * 2u + 1u] = kHex[bytes[i] & 0x0Fu];
    }
    out_hex[bytes.size() * 2u] = '\0';
    return true;
}

bool hexToBytes(const char* hex, fl::span<u8> out_bytes) FL_NO_EXCEPT {
    if (!hex) return false;
    const size_t expected_len = out_bytes.size() * 2u;
    if (fl::strlen(hex) != expected_len) return false;
    for (size_t i = 0u; i < out_bytes.size(); ++i) {
        const auto nib = [](char c) -> int {
            if (c >= '0' && c <= '9') return c - '0';
            if (c >= 'a' && c <= 'f') return c - 'a' + 10;
            if (c >= 'A' && c <= 'F') return c - 'A' + 10;
            return -1;
        };
        const int hi = nib(hex[i * 2u]);
        const int lo = nib(hex[i * 2u + 1u]);
        if (hi < 0 || lo < 0) return false;
        out_bytes[i] = static_cast<u8>((static_cast<u32>(hi) << 4) | static_cast<u32>(lo));
    }
    return true;
}

bool deriveFleetKeyFromToken(const char* token,
                             fl::span<u8, kFleetKeyBytes> out_key) FL_NO_EXCEPT {
    if (!token || token[0] == '\0') return false;
    const size_t len = fl::strlen(token);
    // If already a 64-hex SHA-256 key (from fbuild / fastled.dev), decode directly
    if (len == kFleetKeyHexLen && hexToBytes(token, fl::span<u8>(out_key))) {
        return true;
    }
    // Otherwise expand arbitrary pairing token into 32 bytes via rotating-XOR + MurmurHash3
    static constexpr u8 kSeedA[kFleetKeyBytes] = {
        0x6Au, 0x09u, 0xE6u, 0x67u, 0xBBu, 0x67u, 0xAEu, 0x85u,
        0x3Cu, 0x6Eu, 0xF3u, 0x72u, 0xA5u, 0x4Fu, 0xF5u, 0x3Au,
        0x51u, 0x0Eu, 0x52u, 0x7Fu, 0x9Bu, 0x05u, 0x68u, 0x8Cu,
        0x1Fu, 0x83u, 0xD9u, 0xABu, 0x5Bu, 0xE0u, 0xCDu, 0x19u,
    };
    static constexpr u8 kSeedB[kFleetKeyBytes] = {
        0xCBu, 0xBBu, 0x9Du, 0x5Du, 0x62u, 0x9Au, 0x29u, 0x2Au,
        0x91u, 0x59u, 0x01u, 0x5Au, 0x15u, 0x2Fu, 0xECu, 0xD8u,
        0x67u, 0x33u, 0x26u, 0x67u, 0x8Eu, 0xB4u, 0x4Au, 0x87u,
        0xDBu, 0x0Cu, 0x2Eu, 0x0Du, 0x47u, 0xB5u, 0x48u, 0x1Du,
    };
    const fl::span<const u8> tok_bytes(
        static_cast<const u8*>(static_cast<const void*>(token)), len);
    xorMurmurHash128(fl::span<const u8, kFleetKeyBytes>(kSeedA), tok_bytes,
                     fl::span<u8, kPeerProofBytes>(out_key.data(), kPeerProofBytes));
    xorMurmurHash128(fl::span<const u8, kFleetKeyBytes>(kSeedB), tok_bytes,
                     fl::span<u8, kPeerProofBytes>(out_key.data() + kPeerProofBytes, kPeerProofBytes));
    return true;
}

bool computeChallengeProof(fl::span<const u8, kFleetKeyBytes> key,
                           const char* device_name,
                           const char* client_str,
                           fl::span<char, kPeerProofHexLen + 1u> out_hex) FL_NO_EXCEPT {
    out_hex[0] = '\0';
    if (!device_name || device_name[0] == '\0' || !client_str || client_str[0] == '\0') {
        return false;
    }
    XorMurmurState ctx;
    ctx.init(key);
    ctx.updateStr("fastled-peer-v1:");
    ctx.updateStr(device_name);
    ctx.updateStr(":");
    ctx.updateStr(client_str);
    u8 sig[kPeerProofBytes];
    ctx.finish(fl::span<u8, kPeerProofBytes>(sig));
    const bool ok = bytesToLowerHex(fl::span<const u8>(sig, sizeof(sig)),
                                    fl::span<char>(out_hex));
    scrubMem(sig, sizeof(sig));
    return ok;
}

bool verifyChallengeProof(fl::span<const u8, kFleetKeyBytes> key,
                          const char* device_name,
                          const char* client_str,
                          const char* proof_hex) FL_NO_EXCEPT {
    if (!proof_hex || fl::strlen(proof_hex) != kPeerProofHexLen) return false;
    u8 provided[kPeerProofBytes];
    if (!hexToBytes(proof_hex, fl::span<u8>(provided, sizeof(provided)))) {
        return false;
    }
    char expected_hex[kPeerProofHexLen + 1u] = {};
    if (!computeChallengeProof(key, device_name, client_str,
                               fl::span<char, kPeerProofHexLen + 1u>(expected_hex))) {
        scrubMem(provided, sizeof(provided));
        return false;
    }
    u8 expected[kPeerProofBytes];
    const bool ok = hexToBytes(expected_hex, fl::span<u8>(expected, sizeof(expected))) &&
                    constantTimeEquals(fl::span<const u8>(provided, sizeof(provided)),
                                       fl::span<const u8>(expected, sizeof(expected)));
    scrubMem(provided, sizeof(provided));
    scrubMem(expected, sizeof(expected));
    scrubMem(expected_hex, sizeof(expected_hex));
    return ok;
}

bool computePeerWifiProof(fl::span<const u8, kFleetKeyBytes> key,
                          const char* from_peer,
                          const char* nonce,
                          const char* ssid,
                          const char* pass,
                          fl::span<char, kPeerProofHexLen + 1u> out_hex) FL_NO_EXCEPT {
    out_hex[0] = '\0';
    if (!nonce || nonce[0] == '\0' || !ssid || ssid[0] == '\0') {
        return false;
    }
    XorMurmurState ctx;
    ctx.init(key);
    ctx.updateStr("fastled-wifi-v1:");
    ctx.updateStr(from_peer ? from_peer : "");
    ctx.updateStr(":");
    ctx.updateStr(nonce);
    ctx.updateStr(":");
    ctx.updateStr(ssid);
    ctx.updateStr(":");
    ctx.updateStr(pass ? pass : "");
    u8 sig[kPeerProofBytes];
    ctx.finish(fl::span<u8, kPeerProofBytes>(sig));
    const bool ok = bytesToLowerHex(fl::span<const u8>(sig, sizeof(sig)),
                                    fl::span<char>(out_hex));
    scrubMem(sig, sizeof(sig));
    return ok;
}

bool verifyPeerWifiProof(fl::span<const u8, kFleetKeyBytes> key,
                         const char* from_peer,
                         const char* nonce,
                         const char* ssid,
                         const char* pass,
                         const char* proof_hex) FL_NO_EXCEPT {
    if (!proof_hex || fl::strlen(proof_hex) != kPeerProofHexLen) return false;
    u8 provided[kPeerProofBytes];
    if (!hexToBytes(proof_hex, fl::span<u8>(provided, sizeof(provided)))) {
        return false;
    }
    char expected_hex[kPeerProofHexLen + 1u] = {};
    if (!computePeerWifiProof(key, from_peer, nonce, ssid, pass,
                              fl::span<char, kPeerProofHexLen + 1u>(expected_hex))) {
        scrubMem(provided, sizeof(provided));
        return false;
    }
    u8 expected[kPeerProofBytes];
    const bool ok = hexToBytes(expected_hex, fl::span<u8>(expected, sizeof(expected))) &&
                    constantTimeEquals(fl::span<const u8>(provided, sizeof(provided)),
                                       fl::span<const u8>(expected, sizeof(expected)));
    scrubMem(provided, sizeof(provided));
    scrubMem(expected, sizeof(expected));
    scrubMem(expected_hex, sizeof(expected_hex));
    return ok;
}

size_t formatPeerChallengeJson(const char* device_name,
                               const char* client_str,
                               const char* server_nonce,
                               const char* proof_hex,
                               char* out, size_t cap) FL_NO_EXCEPT {
    const bool has_proof = (proof_hex && proof_hex[0] != '\0');
    StrWriter w(out, cap);
    w.appendStr("{\"name\":");
    w.appendJsonString(device_name ? device_name : "");
    w.appendStr(",\"client\":");
    w.appendJsonString(client_str ? client_str : "");
    w.appendStr(",\"nonce\":");
    w.appendJsonString(server_nonce ? server_nonce : "");
    w.appendStr(",\"auth\":");
    w.appendJsonString(has_proof ? "xor-murmur3" : "none");
    w.appendStr(",\"proof\":");
    w.appendJsonString(has_proof ? proof_hex : "");
    w.appendChar('}');
    return w.len();
}

bool parsePeerChallengeJson(fl::span<const u8> payload,
                            PeerChallengeResponse& out) FL_NO_EXCEPT {
    out = PeerChallengeResponse{};
    if (payload.empty()) return false;
    const char* raw = static_cast<const char*>(static_cast<const void*>(payload.data()));
    JsonScanner sc(raw, payload.size());
    if (!sc.consume('\x7b')) return false;
    bool trunc = false;
    if (!sc.consume('\x7d')) {
        while (true) {
            char key[16] = {};
            if (!sc.readString(key, sizeof(key), trunc) || !sc.consume(':')) return false;
            if (fl::strcmp(key, "name") == 0) {
                if (!sc.readString(out.mName, sizeof(out.mName), trunc)) return false;
            } else if (fl::strcmp(key, "client") == 0) {
                if (!sc.readString(out.mClient, sizeof(out.mClient), trunc)) return false;
            } else if (fl::strcmp(key, "nonce") == 0) {
                if (!sc.readString(out.mNonce, sizeof(out.mNonce), trunc) || trunc) return false;
            } else if (fl::strcmp(key, "auth") == 0) {
                char mode[24] = {};
                if (!sc.readString(mode, sizeof(mode), trunc)) return false;
                out.mHasAuth = (fl::strcmp(mode, "xor-murmur3") == 0);
            } else if (fl::strcmp(key, "proof") == 0) {
                if (!sc.readString(out.mProof, sizeof(out.mProof), trunc) || trunc) return false;
            } else {
                if (!sc.skipValue()) return false;
            }
            if (sc.consume('\x7d')) break;
            if (!sc.consume(',')) return false;
        }
    }
    return out.mName[0] != '\0';
}

bool isCaptiveProbePath(const char* path) FL_NO_EXCEPT {
    if (!path) return false;
    return fl::strcmp(path, "/generate_204") == 0 ||
           fl::strcmp(path, "/gen_204") == 0 ||
           fl::strcmp(path, "/hotspot-detect.html") == 0 ||
           fl::strcmp(path, "/library/test/success.html") == 0 ||
           fl::strcmp(path, "/connecttest.txt") == 0 ||
           fl::strcmp(path, "/ncsi.txt") == 0 ||
           fl::strcmp(path, "/fwlink") == 0 ||
           fl::strcmp(path, "/redirect") == 0 ||
           fl::strcmp(path, "/canonical.html") == 0 ||
           fl::strcmp(path, "/success.txt") == 0;
}

// ---------------------------------------------------------------------------
// JSON Parsers & Serializers
// ---------------------------------------------------------------------------

bool parseWifiPostJson(fl::span<const u8> payload, Credentials& out,
                       char* err_buf, size_t err_cap) FL_NO_EXCEPT {
    out = Credentials{};
    if (err_buf && err_cap > 0u) err_buf[0] = '\0';
    if (payload.empty()) {
        copyStr(err_buf, err_cap, "empty payload");
        return false;
    }
    const char* raw = static_cast<const char*>(static_cast<const void*>(payload.data()));
    JsonScanner sc(raw, payload.size());
    if (!sc.consume('\x7b')) {
        copyStr(err_buf, err_cap, "invalid json");
        return false;
    }
    bool saw_ssid = false;
    bool trunc = false;
    if (!sc.consume('\x7d')) {
        while (true) {
            char key[24] = {};
            if (!sc.readString(key, sizeof(key), trunc) || !sc.consume(':')) {
                copyStr(err_buf, err_cap, "malformed json");
                return false;
            }
            if (fl::strcmp(key, "ssid") == 0) {
                if (!sc.readString(out.mSsid, sizeof(out.mSsid), trunc)) {
                    copyStr(err_buf, err_cap, "bad ssid");
                    return false;
                }
                if (trunc) {
                    copyStr(err_buf, err_cap, "ssid too long");
                    return false;
                }
                saw_ssid = true;
            } else if (fl::strcmp(key, "pass") == 0 || fl::strcmp(key, "password") == 0) {
                if (!sc.readString(out.mPass, sizeof(out.mPass), trunc)) {
                    copyStr(err_buf, err_cap, "bad pass");
                    return false;
                }
                if (trunc) {
                    copyStr(err_buf, err_cap, "pass too long");
                    return false;
                }
            } else if (fl::strcmp(key, "priority") == 0) {
                i64 pv = 150;
                if (!sc.readInt(pv)) {
                    copyStr(err_buf, err_cap, "bad priority");
                    return false;
                }
                if (pv < 0) pv = 0;
                if (pv > 255) pv = 255;
                out.mPriority = static_cast<u8>(pv);
            } else if (fl::strcmp(key, "share") == 0) {
                bool share = true;
                if (!sc.readBool(share)) {
                    copyStr(err_buf, err_cap, "bad share flag");
                    return false;
                }
                out.mShareWithPeers = share;
                out.mShareChoiceMade = true;
            } else {
                if (!sc.skipValue()) {
                    copyStr(err_buf, err_cap, "bad json value");
                    return false;
                }
            }
            if (sc.consume('\x7d')) break;
            if (!sc.consume(',')) {
                copyStr(err_buf, err_cap, "malformed json");
                return false;
            }
        }
    }
    if (!saw_ssid || out.mSsid[0] == '\0') {
        copyStr(err_buf, err_cap, "ssid required");
        return false;
    }
    return true;
}

bool parseForgetPostJson(fl::span<const u8> payload, char* ssid_out, size_t ssid_cap,
                         char* err_buf, size_t err_cap) FL_NO_EXCEPT {
    if (ssid_out && ssid_cap > 0u) ssid_out[0] = '\0';
    if (err_buf && err_cap > 0u) err_buf[0] = '\0';
    if (payload.empty()) {
        copyStr(err_buf, err_cap, "empty payload");
        return false;
    }
    const char* raw = static_cast<const char*>(static_cast<const void*>(payload.data()));
    JsonScanner sc(raw, payload.size());
    if (!sc.consume('\x7b')) {
        copyStr(err_buf, err_cap, "invalid json");
        return false;
    }
    bool saw = false;
    bool trunc = false;
    if (!sc.consume('\x7d')) {
        while (true) {
            char key[16] = {};
            if (!sc.readString(key, sizeof(key), trunc) || !sc.consume(':')) {
                copyStr(err_buf, err_cap, "malformed json");
                return false;
            }
            if (fl::strcmp(key, "ssid") == 0) {
                if (!sc.readString(ssid_out, ssid_cap, trunc) || trunc) {
                    copyStr(err_buf, err_cap, "bad ssid");
                    return false;
                }
                saw = true;
            } else if (!sc.skipValue()) {
                copyStr(err_buf, err_cap, "bad value");
                return false;
            }
            if (sc.consume('\x7d')) break;
            if (!sc.consume(',')) {
                copyStr(err_buf, err_cap, "malformed json");
                return false;
            }
        }
    }
    if (!saw || !ssid_out || ssid_out[0] == '\0') {
        copyStr(err_buf, err_cap, "ssid required");
        return false;
    }
    return true;
}

bool parsePeerWifiJson(fl::span<const u8> payload, Credentials& out,
                       char* err_buf, size_t err_cap) FL_NO_EXCEPT {
    out = Credentials{};
    out.mPriority = 120u;
    if (err_buf && err_cap > 0u) err_buf[0] = '\0';
    if (payload.empty()) {
        copyStr(err_buf, err_cap, "empty peer payload");
        return false;
    }
    const char* raw = static_cast<const char*>(static_cast<const void*>(payload.data()));
    JsonScanner sc(raw, payload.size());
    if (!sc.consume('\x7b')) {
        copyStr(err_buf, err_cap, "invalid peer json");
        return false;
    }
    bool saw_ssid = false;
    bool saw_hops = false;
    bool trunc = false;
    if (!sc.consume('\x7d')) {
        while (true) {
            char key[24] = {};
            if (!sc.readString(key, sizeof(key), trunc) || !sc.consume(':')) {
                copyStr(err_buf, err_cap, "malformed peer json");
                return false;
            }
            if (fl::strcmp(key, "ssid") == 0) {
                if (!sc.readString(out.mSsid, sizeof(out.mSsid), trunc) || trunc) {
                    copyStr(err_buf, err_cap, "bad ssid");
                    return false;
                }
                saw_ssid = true;
            } else if (fl::strcmp(key, "pass") == 0) {
                if (!sc.readString(out.mPass, sizeof(out.mPass), trunc) || trunc) {
                    copyStr(err_buf, err_cap, "bad pass");
                    return false;
                }
            } else if (fl::strcmp(key, "from") == 0) {
                if (!sc.readString(out.mFromPeer, sizeof(out.mFromPeer), trunc)) {
                    copyStr(err_buf, err_cap, "bad from");
                    return false;
                }
            } else if (fl::strcmp(key, "gen") == 0) {
                i64 v = 0;
                if (!sc.readInt(v) || v < 0) {
                    copyStr(err_buf, err_cap, "bad gen");
                    return false;
                }
                out.mGeneration = static_cast<u32>(v);
            } else if (fl::strcmp(key, "priority") == 0) {
                i64 v = 120;
                if (!sc.readInt(v)) {
                    copyStr(err_buf, err_cap, "bad priority");
                    return false;
                }
                if (v < 0) v = 0;
                if (v > 255) v = 255;
                out.mPriority = static_cast<u8>(v);
            } else if (fl::strcmp(key, "hops") == 0) {
                i64 v = 0;
                if (!sc.readInt(v) || v < 0 || v > 8) {
                    copyStr(err_buf, err_cap, "bad hops");
                    return false;
                }
                out.mHopsLeft = static_cast<u8>(v);
                saw_hops = true;
            } else if (fl::strcmp(key, "nonce") == 0) {
                if (!sc.readString(out.mNonce, sizeof(out.mNonce), trunc) || trunc) {
                    copyStr(err_buf, err_cap, "bad nonce");
                    return false;
                }
            } else if (fl::strcmp(key, "proof") == 0) {
                if (!sc.readString(out.mProof, sizeof(out.mProof), trunc) || trunc) {
                    copyStr(err_buf, err_cap, "bad proof");
                    return false;
                }
            } else {
                if (!sc.skipValue()) {
                    copyStr(err_buf, err_cap, "bad peer value");
                    return false;
                }
            }
            if (sc.consume('\x7d')) break;
            if (!sc.consume(',')) {
                copyStr(err_buf, err_cap, "malformed peer json");
                return false;
            }
        }
    }
    if (!saw_ssid || out.mSsid[0] == '\0') {
        copyStr(err_buf, err_cap, "ssid required");
        return false;
    }
    out.mShareWithPeers = saw_hops ? (out.mHopsLeft > 0u) : false;
    // A sibling may only restrict sharing (hop limit reached); it must never
    // re-allow a network this device's user unticked.
    out.mShareChoiceMade = !out.mShareWithPeers;
    return true;
}

size_t formatPeerWifiJson(const Credentials& creds, const char* sender_name,
                          u8 hops_to_send, char* out, size_t cap) FL_NO_EXCEPT {
    StrWriter w(out, cap);
    w.appendStr("{\"ssid\":");
    w.appendJsonString(creds.mSsid);
    w.appendStr(",\"pass\":");
    w.appendJsonString(creds.mPass);
    w.appendStr(",\"from\":");
    w.appendJsonString(sender_name ? sender_name : "");
    w.appendStr(",\"gen\":");
    w.appendU32(creds.mGeneration);
    w.appendStr(",\"priority\":");
    w.appendU32(creds.mPriority);
    w.appendStr(",\"hops\":");
    w.appendU32(hops_to_send);
    if (creds.mNonce[0] != '\0') {
        w.appendStr(",\"nonce\":");
        w.appendJsonString(creds.mNonce);
    }
    if (creds.mProof[0] != '\0') {
        w.appendStr(",\"proof\":");
        w.appendJsonString(creds.mProof);
    }
    w.appendChar('}');
    return w.len();
}

size_t formatStatusJson(const Snapshot& snap, char* out, size_t cap) FL_NO_EXCEPT {
    StrWriter w(out, cap);
    w.appendStr("{\"device\":");
    w.appendJsonString(snap.mDeviceName);
    w.appendStr(",\"ap_ssid\":");
    w.appendJsonString(snap.mApSsid);
    w.appendStr(",\"portal\":");
    w.appendStr(snap.mPortalActive ? "true" : "false");
    w.appendStr(",\"wifi\":");
    w.appendStr(snap.mWifiConnected ? "true" : "false");
    w.appendStr(",\"testing\":");
    w.appendStr(snap.mTestingCredentials ? "true" : "false");
    w.appendStr(",\"sharing\":");
    w.appendStr(snap.mSharingPeers ? "true" : "false");
    w.appendStr(",\"rolled_back\":");
    w.appendStr(snap.mRolledBack ? "true" : "false");
    w.appendStr(",\"scanning\":");
    w.appendStr(snap.mScanning ? "true" : "false");
    w.appendStr(",\"roam_frozen\":");
    w.appendStr(snap.mRoamingFrozen ? "true" : "false");
    w.appendStr(",\"fleet_auth\":");
    w.appendStr(snap.mHasFleetKey ? "true" : "false");
    w.appendStr(",\"can_share\":");
    w.appendStr(snap.mCanShare ? "true" : "false");
    w.appendStr(",\"rssi\":");
    w.appendI32(snap.mRssi);
    w.appendStr(",\"saved\":");
    w.appendU32(snap.mSavedNetworkCount);
    w.appendStr(",\"peers\":");
    w.appendU32(snap.mPeerCount);
    w.appendStr(",\"peer_sessions\":");
    w.appendU32(snap.mPeerSessionCount);
    w.appendStr(",\"swarm_est\":");
    w.appendU32(snap.mEstimatedSwarmSize);
    w.appendStr(",\"quarantined_ips\":");
    w.appendU32(snap.mQuarantinedIpCount);
    w.appendStr(",\"dropped_flood\":");
    w.appendU32(snap.mDroppedFloodPackets);
    w.appendStr(",\"shared\":");
    w.appendU32(snap.mPeersSharedCount);
    w.appendStr(",\"ssid\":");
    w.appendJsonString(snap.mSsid);
    w.appendStr(",\"ip\":");
    w.appendJsonString(snap.mIp);
    w.appendStr(",\"err\":");
    w.appendJsonString(snap.mLastError);
    w.appendChar('}');
    return w.len();
}

size_t formatScanJson(bool scanning, fl::span<const ScanEntry> nets,
                      const PeerTable& peers, char* out, size_t cap) FL_NO_EXCEPT {
    StrWriter w(out, cap);
    w.appendStr("{\"scanning\":");
    w.appendStr(scanning ? "true" : "false");
    w.appendStr(",\"nets\":[");
    bool first = true;
    for (size_t i = 0u; i < nets.size() && i < kMaxScanEntries; ++i) {
        if (nets[i].mSsid[0] == '\0') continue;
        if (w.len() + 96u >= cap) break;
        if (!first) w.appendChar(',');
        first = false;
        w.appendStr("{\"ssid\":");
        w.appendJsonString(nets[i].mSsid);
        w.appendStr(",\"rssi\":");
        w.appendI32(nets[i].mRssi);
        w.appendStr(",\"ch\":");
        w.appendU32(nets[i].mChannel);
        w.appendStr(",\"open\":");
        w.appendStr(nets[i].mOpen ? "true" : "false");
        w.appendChar('}');
    }
    w.appendStr("],\"siblings\":[");
    bool first_p = true;
    const PeerInfo* pdata = peers.data();
    for (size_t i = 0u; i < peers.count(); ++i) {
        const size_t row_start = w.len();
        if (!first_p) w.appendChar(',');
        w.appendStr("{\"name\":");
        w.appendJsonString(pdata[i].mName);
        w.appendStr(",\"ap_ssid\":");
        w.appendJsonString(pdata[i].mApSsid);
        w.appendStr(",\"ip\":");
        w.appendJsonString(pdata[i].mIp);
        w.appendStr(",\"rssi\":");
        w.appendI32(pdata[i].mRssi);
        w.appendStr(",\"needs_wifi\":");
        w.appendStr(pdata[i].mNeedsWifi ? "true" : "false");
        w.appendStr(",\"shared\":");
        w.appendStr(pdata[i].mShared ? "true" : "false");
        // Keep the row only if it is whole and "]}" and the NUL still fit.
        if (!w.appendChar('}') || w.len() + 3u > cap) {
            w.rewind(row_start);
            break;
        }
        first_p = false;
    }
    w.appendStr("]}");
    return w.len();
}

size_t formatPeersJson(const PeerTable& peers, char* out, size_t cap) FL_NO_EXCEPT {
    StrWriter w(out, cap);
    w.appendStr("{\"peers\":[");
    const PeerInfo* pdata = peers.data();
    for (size_t i = 0u; i < peers.count(); ++i) {
        const size_t row_start = w.len();
        if (i > 0u) w.appendChar(',');
        w.appendStr("{\"name\":");
        w.appendJsonString(pdata[i].mName);
        w.appendStr(",\"ap_ssid\":");
        w.appendJsonString(pdata[i].mApSsid);
        w.appendStr(",\"ip\":");
        w.appendJsonString(pdata[i].mIp);
        w.appendStr(",\"rssi\":");
        w.appendI32(pdata[i].mRssi);
        w.appendStr(",\"needs_wifi\":");
        w.appendStr(pdata[i].mNeedsWifi ? "true" : "false");
        w.appendStr(",\"shared\":");
        w.appendStr(pdata[i].mShared ? "true" : "false");
        // Keep the row only if it is whole and "]}" and the NUL still fit.
        if (!w.appendChar('}') || w.len() + 3u > cap) {
            w.rewind(row_start);
            break;
        }
    }
    w.appendStr("]}");
    return w.len();
}

size_t formatSavedNetworksJson(const CredentialTable& table, u32 now_ms,
                               char* out, size_t cap) FL_NO_EXCEPT {
    StrWriter w(out, cap);
    w.appendStr("{\"networks\":[");
    const NetworkRecord* data = table.data();
    for (size_t i = 0u; i < table.count(); ++i) {
        if (w.len() + 96u >= cap) break;
        if (i > 0u) w.appendChar(',');
        w.appendStr("{\"ssid\":");
        w.appendJsonString(data[i].mSsid);
        w.appendStr(",\"priority\":");
        w.appendU32(data[i].mPriority);
        w.appendStr(",\"last_good\":");
        w.appendStr(data[i].mLastGood ? "true" : "false");
        w.appendStr(",\"backed_off\":");
        w.appendStr(table.isBackedOff(data[i], now_ms) ? "true" : "false");
        w.appendStr(",\"failures\":");
        w.appendU32(data[i].mConsecutiveFailures);
        w.appendChar('}');
    }
    w.appendStr("]}");
    return w.len();
}

size_t formatBeaconJson(const char* device_name, const char* ip, i8 rssi,
                        char* out, size_t cap) FL_NO_EXCEPT {
    StrWriter w(out, cap);
    w.appendStr("{\"v\":1,\"t\":\"fl_peer\",\"name\":");
    w.appendJsonString(device_name ? device_name : "");
    w.appendStr(",\"ip\":");
    w.appendJsonString(ip ? ip : "");
    w.appendStr(",\"rssi\":");
    w.appendI32(rssi);
    w.appendChar('}');
    return w.len();
}

bool parseBeaconJson(fl::span<const u8> payload, BeaconMessage& out) FL_NO_EXCEPT {
    out = BeaconMessage{};
    if (payload.empty()) return false;
    const char* raw = static_cast<const char*>(static_cast<const void*>(payload.data()));
    JsonScanner sc(raw, payload.size());
    if (!sc.consume('\x7b')) return false;
    bool valid_type = false;
    bool trunc = false;
    if (!sc.consume('\x7d')) {
        while (true) {
            char key[16] = {};
            if (!sc.readString(key, sizeof(key), trunc) || !sc.consume(':')) return false;
            if (fl::strcmp(key, "t") == 0) {
                char tag[16] = {};
                if (!sc.readString(tag, sizeof(tag), trunc)) return false;
                valid_type = (fl::strcmp(tag, "fl_peer") == 0);
            } else if (fl::strcmp(key, "name") == 0) {
                if (!sc.readString(out.mName, sizeof(out.mName), trunc)) return false;
            } else if (fl::strcmp(key, "ip") == 0) {
                if (!sc.readString(out.mIp, sizeof(out.mIp), trunc)) return false;
            } else if (fl::strcmp(key, "rssi") == 0) {
                i64 r = 0;
                if (!sc.readInt(r)) return false;
                if (r < -127) r = -127;
                if (r > 0) r = 0;
                out.mRssi = static_cast<i8>(r);
            } else {
                if (!sc.skipValue()) return false;
            }
            if (sc.consume('\x7d')) break;
            if (!sc.consume(',')) return false;
        }
    }
    return valid_type && out.mName[0] != '\0';
}

// ---------------------------------------------------------------------------
// Fixed 8-Slot RAM PeerSessionTable (Tenure-Protected Anti-Thrash LRU Cache)
// ---------------------------------------------------------------------------

void PeerSessionTable::clear() FL_NO_EXCEPT {
    for (size_t i = 0u; i < kMaxPeerSessions; ++i) {
        scrubMem(mSlots[i].mSessionKey, sizeof(mSlots[i].mSessionKey));
        mSlots[i] = PeerSession{};
    }
}

bool PeerSessionTable::upsertPending(const char* peer_name, const char* ip,
                                     fl::span<const u8, kFleetKeyBytes> session_key,
                                     const char* server_nonce, u32 now_ms) FL_NO_EXCEPT {
    if (!peer_name || peer_name[0] == '\0') return false;
    pruneExpired(now_ms);

    size_t existing = kMaxPeerSessions;
    size_t free_slot = kMaxPeerSessions;
    size_t oldest_pending = kMaxPeerSessions;
    u32 oldest_pending_age = 0u;
    u8 pending_count = 0u;

    for (size_t i = 0u; i < kMaxPeerSessions; ++i) {
        if (mSlots[i].mState == PeerSessionState::EMPTY) {
            if (free_slot >= kMaxPeerSessions) free_slot = i;
            continue;
        }
        if (fl::strcmp(mSlots[i].mName, peer_name) == 0) {
            existing = i;
        }
        if (mSlots[i].mState == PeerSessionState::PENDING) {
            ++pending_count;
            const u32 age = static_cast<u32>(now_ms - mSlots[i].mLastActiveMs);
            if (oldest_pending >= kMaxPeerSessions || age > oldest_pending_age) {
                oldest_pending = i;
                oldest_pending_age = age;
            }
        }
    }

    size_t idx = existing;
    if (idx >= kMaxPeerSessions) {
        // Hard cap on concurrent half-open PENDING handshakes (<= 2) prevents
        // Sybil / half-open floods from ever starving ESTABLISHED sessions.
        if (pending_count >= kMaxPendingPeerSessions) {
            if (oldest_pending < kMaxPeerSessions && oldest_pending_age >= 2000u) {
                idx = oldest_pending;
            } else {
                return false;
            }
        } else if (free_slot < kMaxPeerSessions) {
            idx = free_slot;
        } else if (oldest_pending < kMaxPeerSessions && oldest_pending_age >= 2000u) {
            // Never allow an uncompleted PENDING handshake to evict an ESTABLISHED peer
            idx = oldest_pending;
        } else {
            return false;
        }
    }

    if (mSlots[idx].mState != PeerSessionState::EMPTY) {
        scrubMem(mSlots[idx].mSessionKey, sizeof(mSlots[idx].mSessionKey));
    }

    PeerSession& s = mSlots[idx];
    s = PeerSession{};
    copyStr(s.mName, sizeof(s.mName), peer_name);
    copyStr(s.mIp, sizeof(s.mIp), ip ? ip : "");
    fl::memcpy(s.mSessionKey, session_key.data(), kFleetKeyBytes);
    copyStr(s.mNonce, sizeof(s.mNonce), server_nonce ? server_nonce : "");
    s.mTxSeq = 0u;
    s.mLastRxSeq = 0u;
    s.mLastActiveMs = now_ms;
    s.mState = PeerSessionState::PENDING;
    return true;
}

bool PeerSessionTable::upsertEstablished(const char* peer_name, const char* ip,
                                         fl::span<const u8, kFleetKeyBytes> session_key,
                                         const char* server_nonce, u32 now_ms,
                                         u32 min_tenure_ms) FL_NO_EXCEPT {
    if (!peer_name || peer_name[0] == '\0') return false;
    pruneExpired(now_ms);

    size_t existing = kMaxPeerSessions;
    size_t free_slot = kMaxPeerSessions;
    size_t oldest_pending = kMaxPeerSessions;
    u32 oldest_pending_age = 0u;
    size_t lru_evictable = kMaxPeerSessions;
    u32 lru_idle_age = 0u;

    for (size_t i = 0u; i < kMaxPeerSessions; ++i) {
        if (mSlots[i].mState == PeerSessionState::EMPTY) {
            if (free_slot >= kMaxPeerSessions) free_slot = i;
            continue;
        }
        if (fl::strcmp(mSlots[i].mName, peer_name) == 0) {
            existing = i;
            break;
        }
        const u32 age = static_cast<u32>(now_ms - mSlots[i].mLastActiveMs);
        if (mSlots[i].mState == PeerSessionState::PENDING) {
            if (oldest_pending >= kMaxPeerSessions || age > oldest_pending_age) {
                oldest_pending = i;
                oldest_pending_age = age;
            }
        } else if (age >= min_tenure_ms) {
            // Tenure-protected LRU: only peers idle >= 30 s may be rotated out
            if (lru_evictable >= kMaxPeerSessions || age > lru_idle_age) {
                lru_evictable = i;
                lru_idle_age = age;
            }
        }
    }

    size_t idx = existing;
    if (idx >= kMaxPeerSessions) {
        if (free_slot < kMaxPeerSessions) {
            idx = free_slot;
        } else if (oldest_pending < kMaxPeerSessions) {
            idx = oldest_pending;
        } else if (lru_evictable < kMaxPeerSessions) {
            idx = lru_evictable;
        } else {
            // All 8 slots are actively serving live peers within min_tenure_ms:
            // decline gracefully instead of triggering an eviction/rejoin storm!
            return false;
        }
    }

    if (mSlots[idx].mState != PeerSessionState::EMPTY) {
        scrubMem(mSlots[idx].mSessionKey, sizeof(mSlots[idx].mSessionKey));
    }

    PeerSession& s = mSlots[idx];
    s = PeerSession{};
    copyStr(s.mName, sizeof(s.mName), peer_name);
    copyStr(s.mIp, sizeof(s.mIp), ip ? ip : "");
    fl::memcpy(s.mSessionKey, session_key.data(), kFleetKeyBytes);
    copyStr(s.mNonce, sizeof(s.mNonce), server_nonce ? server_nonce : "");
    s.mTxSeq = 0u;
    s.mLastRxSeq = 0u;
    s.mLastActiveMs = now_ms;
    s.mState = PeerSessionState::ESTABLISHED;
    return true;
}

bool PeerSessionTable::promoteToEstablished(const char* peer_name, u32 now_ms) FL_NO_EXCEPT {
    if (!peer_name || peer_name[0] == '\0') return false;
    for (size_t i = 0u; i < kMaxPeerSessions; ++i) {
        if (mSlots[i].mState != PeerSessionState::EMPTY &&
            fl::strcmp(mSlots[i].mName, peer_name) == 0) {
            mSlots[i].mState = PeerSessionState::ESTABLISHED;
            mSlots[i].mLastActiveMs = now_ms;
            return true;
        }
    }
    return false;
}

const PeerSession* PeerSessionTable::find(const char* peer_name) const FL_NO_EXCEPT {
    if (!peer_name || peer_name[0] == '\0') return nullptr;
    for (size_t i = 0u; i < kMaxPeerSessions; ++i) {
        if (mSlots[i].mState != PeerSessionState::EMPTY &&
            fl::strcmp(mSlots[i].mName, peer_name) == 0) {
            return &mSlots[i];
        }
    }
    return nullptr;
}

const PeerSession* PeerSessionTable::findEstablished(const char* peer_name) const FL_NO_EXCEPT {
    const PeerSession* s = find(peer_name);
    return (s && s->mState == PeerSessionState::ESTABLISHED) ? s : nullptr;
}

bool PeerSessionTable::nextTxSeq(const char* peer_name, u32& out_seq, u32 now_ms) FL_NO_EXCEPT {
    if (!peer_name || peer_name[0] == '\0') return false;
    for (size_t i = 0u; i < kMaxPeerSessions; ++i) {
        if (mSlots[i].mState == PeerSessionState::ESTABLISHED &&
            fl::strcmp(mSlots[i].mName, peer_name) == 0) {
            ++mSlots[i].mTxSeq;
            if (mSlots[i].mTxSeq == 0u) {
                mSlots[i].mTxSeq = 1u;
            }
            mSlots[i].mLastActiveMs = now_ms;
            out_seq = mSlots[i].mTxSeq;
            return true;
        }
    }
    return false;
}

bool PeerSessionTable::acceptRxSeq(const char* peer_name, u32 seq,
                                   const char* ip, u32 now_ms) FL_NO_EXCEPT {
    if (!peer_name || peer_name[0] == '\0' || seq == 0u) return false;
    for (size_t i = 0u; i < kMaxPeerSessions; ++i) {
        if (mSlots[i].mState == PeerSessionState::ESTABLISHED &&
            fl::strcmp(mSlots[i].mName, peer_name) == 0) {
            if (seq <= mSlots[i].mLastRxSeq) {
                return false;  // Replay or out-of-order rejected
            }
            mSlots[i].mLastRxSeq = seq;
            mSlots[i].mLastActiveMs = now_ms;
            if (ip && ip[0] != '\0') {
                copyStr(mSlots[i].mIp, sizeof(mSlots[i].mIp), ip);
            }
            return true;
        }
    }
    return false;
}

void PeerSessionTable::touch(const char* peer_name, const char* ip, u32 now_ms) FL_NO_EXCEPT {
    if (!peer_name || peer_name[0] == '\0') return;
    for (size_t i = 0u; i < kMaxPeerSessions; ++i) {
        if (mSlots[i].mState == PeerSessionState::ESTABLISHED &&
            fl::strcmp(mSlots[i].mName, peer_name) == 0) {
            mSlots[i].mLastActiveMs = now_ms;
            if (ip && ip[0] != '\0') {
                copyStr(mSlots[i].mIp, sizeof(mSlots[i].mIp), ip);
            }
            return;
        }
    }
}

bool PeerSessionTable::remove(const char* peer_name) FL_NO_EXCEPT {
    if (!peer_name || peer_name[0] == '\0') return false;
    for (size_t i = 0u; i < kMaxPeerSessions; ++i) {
        if (mSlots[i].mState != PeerSessionState::EMPTY &&
            fl::strcmp(mSlots[i].mName, peer_name) == 0) {
            scrubMem(mSlots[i].mSessionKey, sizeof(mSlots[i].mSessionKey));
            mSlots[i] = PeerSession{};
            return true;
        }
    }
    return false;
}

size_t PeerSessionTable::pruneExpired(u32 now_ms, u32 pending_ttl_ms,
                                      u32 session_ttl_ms) FL_NO_EXCEPT {
    size_t pruned = 0u;
    for (size_t i = 0u; i < kMaxPeerSessions; ++i) {
        if (mSlots[i].mState == PeerSessionState::EMPTY) continue;
        const u32 ttl = (mSlots[i].mState == PeerSessionState::PENDING)
                            ? pending_ttl_ms
                            : session_ttl_ms;
        if (static_cast<u32>(now_ms - mSlots[i].mLastActiveMs) > ttl) {
            scrubMem(mSlots[i].mSessionKey, sizeof(mSlots[i].mSessionKey));
            mSlots[i] = PeerSession{};
            ++pruned;
        }
    }
    return pruned;
}

u8 PeerSessionTable::countEstablished() const FL_NO_EXCEPT {
    u8 n = 0u;
    for (size_t i = 0u; i < kMaxPeerSessions; ++i) {
        if (mSlots[i].mState == PeerSessionState::ESTABLISHED) ++n;
    }
    return n;
}

u8 PeerSessionTable::countPending() const FL_NO_EXCEPT {
    u8 n = 0u;
    for (size_t i = 0u; i < kMaxPeerSessions; ++i) {
        if (mSlots[i].mState == PeerSessionState::PENDING) ++n;
    }
    return n;
}

u8 PeerSessionTable::countActive() const FL_NO_EXCEPT {
    u8 n = 0u;
    for (size_t i = 0u; i < kMaxPeerSessions; ++i) {
        if (mSlots[i].mState != PeerSessionState::EMPTY) ++n;
    }
    return n;
}

// ---------------------------------------------------------------------------
// 64-Bit 2-Epoch Linear-Counting Swarm Size Estimator (Zero Float Math)
// ---------------------------------------------------------------------------

namespace {

inline u8 popcount64(u64 x) FL_NO_EXCEPT {
    u8 c = 0u;
    while (x != 0u) {
        x &= (x - 1u);
        ++c;
    }
    return c;
}

inline u16 linearCount64(u64 mask) FL_NO_EXCEPT {
    // Exact round(-64 * ln((64 - k) / 64)) for k = 0..64 set bits
    static constexpr u16 kLcTable[65] = {
        0u,   1u,   2u,   3u,   4u,   5u,   6u,   7u,   9u,   10u,  11u,
        12u,  13u,  15u,  16u,  17u,  18u,  20u,  21u,  23u,  24u,  25u,
        27u,  28u,  30u,  32u,  33u,  35u,  37u,  39u,  40u,  42u,  44u,
        46u,  48u,  51u,  53u,  55u,  58u,  60u,  63u,  65u,  68u,  71u,
        74u,  78u,  81u,  85u,  89u,  93u,  97u,  102u, 107u, 113u, 119u,
        126u, 133u, 142u, 151u, 163u, 177u, 196u, 222u, 266u, 266u,
    };
    const u8 bits = popcount64(mask);
    return kLcTable[bits <= 64u ? bits : 64u];
}

inline u32 hashStrAligned32(const char* s, u32 seed) FL_NO_EXCEPT {
    if (!s || s[0] == '\0') return 0u;
    u32 buf[16] = {};
    const size_t raw_len = fl::strlen(s);
    const size_t len = raw_len < sizeof(buf) ? raw_len : sizeof(buf);
    fl::memcpy(buf, s, len);
    return fl::MurmurHash3_x86_32(buf, len, seed);
}

}  // namespace

void SwarmEstimator::clear() FL_NO_EXCEPT {
    mCurrIpMask = 0u;
    mPrevIpMask = 0u;
    mCurrAuthMask = 0u;
    mPrevAuthMask = 0u;
    mEpochStartMs = 0u;
    mInitialized = false;
}

void SwarmEstimator::tick(u32 now_ms) FL_NO_EXCEPT {
    if (!mInitialized) {
        mEpochStartMs = now_ms;
        mInitialized = true;
        return;
    }
    const u32 elapsed = static_cast<u32>(now_ms - mEpochStartMs);
    if (elapsed >= kSwarmEpochMs * 2u) {
        mPrevIpMask = 0u;
        mCurrIpMask = 0u;
        mPrevAuthMask = 0u;
        mCurrAuthMask = 0u;
        mEpochStartMs = now_ms;
    } else if (elapsed >= kSwarmEpochMs) {
        mPrevIpMask = mCurrIpMask;
        mCurrIpMask = 0u;
        mPrevAuthMask = mCurrAuthMask;
        mCurrAuthMask = 0u;
        mEpochStartMs += kSwarmEpochMs;
    }
}

void SwarmEstimator::observeIp(const char* ip, u32 now_ms) FL_NO_EXCEPT {
    if (!ip || ip[0] == '\0') return;
    tick(now_ms);
    const u32 h = hashStrAligned32(ip, 0x517CC1B7u);
    mCurrIpMask |= (static_cast<u64>(1u) << (h & 63u));
}

void SwarmEstimator::observeVerifiedPeer(const char* peer_name, u32 now_ms) FL_NO_EXCEPT {
    if (!peer_name || peer_name[0] == '\0') return;
    tick(now_ms);
    const u32 h = hashStrAligned32(peer_name, 0x9E3779B9u);
    mCurrAuthMask |= (static_cast<u64>(1u) << (h & 63u));
}

u16 SwarmEstimator::estimateObserved(u32 now_ms) const FL_NO_EXCEPT {
    if (!mInitialized) return 0u;
    const u32 elapsed = static_cast<u32>(now_ms - mEpochStartMs);
    if (elapsed >= kSwarmEpochMs * 2u) return 0u;
    const u64 mask = (elapsed >= kSwarmEpochMs) ? mCurrIpMask : (mCurrIpMask | mPrevIpMask);
    return linearCount64(mask);
}

u16 SwarmEstimator::estimateVerified(u32 now_ms) const FL_NO_EXCEPT {
    if (!mInitialized) return 0u;
    const u32 elapsed = static_cast<u32>(now_ms - mEpochStartMs);
    if (elapsed >= kSwarmEpochMs * 2u) return 0u;
    const u64 mask = (elapsed >= kSwarmEpochMs) ? mCurrAuthMask : (mCurrAuthMask | mPrevAuthMask);
    return linearCount64(mask);
}

u16 SwarmEstimator::estimateSwarmSize(u32 now_ms) const FL_NO_EXCEPT {
    const u16 obs = estimateObserved(now_ms);
    const u16 ver = estimateVerified(now_ms);
    return ver > obs ? ver : obs;
}

// ---------------------------------------------------------------------------
// PeerFloodGuard (Sybil Name-Flood Quarantine + Storm Rate Limits + Backoff)
// ---------------------------------------------------------------------------

void PeerFloodGuard::clear() FL_NO_EXCEPT {
    for (size_t i = 0u; i < kMaxTrackedIps; ++i) {
        mIps[i] = IpRecord{};
    }
    for (size_t i = 0u; i < kMaxBackoffPeers; ++i) {
        mBackoffs[i] = PeerBackoffRecord{};
    }
    mGlobalHsWindowMs = 0u;
    mGlobalHsCount = 0u;
    mGlobalRekeyWindowMs = 0u;
    mGlobalRekeyCount = 0u;
    mDroppedPackets = 0u;
}

bool PeerFloodGuard::allowInbound(const char* src_ip, const char* claimed_name,
                                  u32 now_ms) FL_NO_EXCEPT {
    if (!src_ip || src_ip[0] == '\0') return true;
    prune(now_ms);

    size_t idx = kMaxTrackedIps;
    size_t free_slot = kMaxTrackedIps;
    size_t lru_normal = kMaxTrackedIps;
    u32 lru_age = 0u;

    for (size_t i = 0u; i < kMaxTrackedIps; ++i) {
        if (!mIps[i].mInUse) {
            if (free_slot >= kMaxTrackedIps) free_slot = i;
            continue;
        }
        if (fl::strcmp(mIps[i].mIp, src_ip) == 0) {
            idx = i;
            break;
        }
        // Prefer evicting non-quarantined entries so bad actors stay quarantined
        if (!mIps[i].mQuarantined) {
            const u32 age = static_cast<u32>(now_ms - mIps[i].mLastSeenMs);
            if (lru_normal >= kMaxTrackedIps || age > lru_age) {
                lru_normal = i;
                lru_age = age;
            }
        }
    }

    if (idx >= kMaxTrackedIps) {
        if (free_slot < kMaxTrackedIps) {
            idx = free_slot;
        } else if (lru_normal < kMaxTrackedIps) {
            idx = lru_normal;
        } else {
            // All 8 tracker slots hold active quarantined bad actors -> fail safe by
            // resetting the oldest entry only if none free, keeping protection bounded.
            idx = 0u;
            u32 oldest = 0u;
            for (size_t i = 0u; i < kMaxTrackedIps; ++i) {
                const u32 age = static_cast<u32>(now_ms - mIps[i].mLastSeenMs);
                if (age >= oldest) {
                    oldest = age;
                    idx = i;
                }
            }
        }
        mIps[idx] = IpRecord{};
        mIps[idx].mInUse = true;
        copyStr(mIps[idx].mIp, sizeof(mIps[idx].mIp), src_ip);
        mIps[idx].mBurstStartMs = now_ms;
        mIps[idx].mNameWindowStartMs = now_ms;
    }

    IpRecord& rec = mIps[idx];
    rec.mLastSeenMs = now_ms;

    if (rec.mQuarantined) {
        if (static_cast<u32>(now_ms - rec.mQuarantineStartMs) < rec.mQuarantineDurationMs) {
            if (mDroppedPackets < 0xFFFFFFFFu) ++mDroppedPackets;
            return false;
        }
        // Self-heal: quarantine expired cleanly
        rec.mQuarantined = false;
        rec.mBurstStartMs = now_ms;
        rec.mBurstCount = 0u;
        rec.mNameWindowStartMs = now_ms;
        rec.mDistinctNames = 0u;
    }

    const auto quarantineNow = [&]() {
        if (rec.mStrikes < 5u) ++rec.mStrikes;
        const u32 shift = (rec.mStrikes > 1u) ? static_cast<u32>(rec.mStrikes - 1u) : 0u;
        u32 dur = kQuarantineBaseMs << (shift < 3u ? shift : 3u);
        if (dur > kQuarantineMaxMs || dur < kQuarantineBaseMs) dur = kQuarantineMaxMs;
        rec.mQuarantined = true;
        rec.mQuarantineStartMs = now_ms;
        rec.mQuarantineDurationMs = dur;
        if (mDroppedPackets < 0xFFFFFFFFu) ++mDroppedPackets;
    };

    // 1) Per-IP burst rate limit (> 12 packets / 10 s -> quarantine)
    if (static_cast<u32>(now_ms - rec.mBurstStartMs) >= kFloodBurstWindowMs) {
        rec.mBurstStartMs = now_ms;
        rec.mBurstCount = 0u;
    }
    if (rec.mBurstCount >= kFloodMaxPktsPerWindow) {
        quarantineNow();
        return false;
    }
    ++rec.mBurstCount;

    // 2) Sybil rapid name-flood detection (> 2 distinct names from 1 IP in 60 s -> quarantine)
    if (claimed_name && claimed_name[0] != '\0') {
        if (static_cast<u32>(now_ms - rec.mNameWindowStartMs) >= kSybilNameWindowMs) {
            rec.mNameWindowStartMs = now_ms;
            rec.mDistinctNames = 0u;
        }
        const u32 nh = hashStrAligned32(claimed_name, 0x27D4EB2Fu);
        bool seen = false;
        for (u8 i = 0u; i < rec.mDistinctNames && i < kSybilMaxNamesPerIp; ++i) {
            if (rec.mNameHashes[i] == nh) {
                seen = true;
                break;
            }
        }
        if (!seen) {
            if (rec.mDistinctNames >= kSybilMaxNamesPerIp) {
                quarantineNow();
                return false;
            }
            rec.mNameHashes[rec.mDistinctNames++] = nh;
        }
    }

    return true;
}

bool PeerFloodGuard::allowGlobalHandshake(u32 now_ms) FL_NO_EXCEPT {
    if (mGlobalHsCount == 0u ||
        static_cast<u32>(now_ms - mGlobalHsWindowMs) >= kFloodBurstWindowMs) {
        mGlobalHsWindowMs = now_ms;
        mGlobalHsCount = 1u;
        return true;
    }
    if (mGlobalHsCount >= kGlobalMaxHandshakesPerWindow) {
        if (mDroppedPackets < 0xFFFFFFFFu) ++mDroppedPackets;
        return false;
    }
    ++mGlobalHsCount;
    return true;
}

bool PeerFloodGuard::allowGlobalRekey(u32 now_ms) FL_NO_EXCEPT {
    if (mGlobalRekeyCount == 0u ||
        static_cast<u32>(now_ms - mGlobalRekeyWindowMs) >= kFloodBurstWindowMs) {
        mGlobalRekeyWindowMs = now_ms;
        mGlobalRekeyCount = 1u;
        return true;
    }
    if (mGlobalRekeyCount >= kGlobalMaxRekeysPerWindow) {
        if (mDroppedPackets < 0xFFFFFFFFu) ++mDroppedPackets;
        return false;
    }
    ++mGlobalRekeyCount;
    return true;
}

bool PeerFloodGuard::isPeerBackedOff(const char* peer_name, u32 now_ms) const FL_NO_EXCEPT {
    if (!peer_name || peer_name[0] == '\0') return false;
    for (size_t i = 0u; i < kMaxBackoffPeers; ++i) {
        if (mBackoffs[i].mInUse && fl::strcmp(mBackoffs[i].mName, peer_name) == 0) {
            return static_cast<u32>(now_ms - mBackoffs[i].mStartMs) < mBackoffs[i].mDurationMs;
        }
    }
    return false;
}

void PeerFloodGuard::recordPeerBackoff(const char* peer_name, u32 now_ms) FL_NO_EXCEPT {
    if (!peer_name || peer_name[0] == '\0') return;
    size_t idx = kMaxBackoffPeers;
    size_t free_slot = kMaxBackoffPeers;
    size_t oldest = 0u;
    u32 oldest_age = 0u;
    for (size_t i = 0u; i < kMaxBackoffPeers; ++i) {
        if (!mBackoffs[i].mInUse) {
            if (free_slot >= kMaxBackoffPeers) free_slot = i;
            continue;
        }
        if (fl::strcmp(mBackoffs[i].mName, peer_name) == 0) {
            idx = i;
            break;
        }
        const u32 age = static_cast<u32>(now_ms - mBackoffs[i].mStartMs);
        if (age >= oldest_age) {
            oldest_age = age;
            oldest = i;
        }
    }
    if (idx >= kMaxBackoffPeers) {
        idx = (free_slot < kMaxBackoffPeers) ? free_slot : oldest;
        mBackoffs[idx] = PeerBackoffRecord{};
        mBackoffs[idx].mInUse = true;
        copyStr(mBackoffs[idx].mName, sizeof(mBackoffs[idx].mName), peer_name);
    }
    PeerBackoffRecord& rec = mBackoffs[idx];
    if (rec.mAttempts < 6u) ++rec.mAttempts;
    const u32 shift = (rec.mAttempts > 1u)
                          ? ((rec.mAttempts - 1u) < 4u ? static_cast<u32>(rec.mAttempts - 1u) : 4u)
                          : 0u;
    u32 delay = kRejoinBackoffBaseMs << shift;
    if (delay > kRejoinBackoffMaxMs || delay < kRejoinBackoffBaseMs) delay = kRejoinBackoffMaxMs;
    const u32 jitter = (delay * ((hashSsidSmall(peer_name) + rec.mAttempts) & 0x0Fu)) / 100u;
    u32 total = delay + jitter;
    if (total > kRejoinBackoffMaxMs) total = kRejoinBackoffMaxMs;
    rec.mStartMs = now_ms;
    rec.mDurationMs = total;
}

void PeerFloodGuard::clearPeerBackoff(const char* peer_name) FL_NO_EXCEPT {
    if (!peer_name || peer_name[0] == '\0') return;
    for (size_t i = 0u; i < kMaxBackoffPeers; ++i) {
        if (mBackoffs[i].mInUse && fl::strcmp(mBackoffs[i].mName, peer_name) == 0) {
            mBackoffs[i] = PeerBackoffRecord{};
            return;
        }
    }
}

void PeerFloodGuard::prune(u32 now_ms) FL_NO_EXCEPT {
    for (size_t i = 0u; i < kMaxTrackedIps; ++i) {
        if (!mIps[i].mInUse) continue;
        if (mIps[i].mQuarantined &&
            static_cast<u32>(now_ms - mIps[i].mQuarantineStartMs) >= mIps[i].mQuarantineDurationMs) {
            mIps[i].mQuarantined = false;
            mIps[i].mBurstCount = 0u;
            mIps[i].mDistinctNames = 0u;
            mIps[i].mBurstStartMs = now_ms;
            mIps[i].mNameWindowStartMs = now_ms;
        } else if (!mIps[i].mQuarantined &&
                   static_cast<u32>(now_ms - mIps[i].mLastSeenMs) > kQuarantineMaxMs) {
            mIps[i] = IpRecord{};
        }
    }
    for (size_t i = 0u; i < kMaxBackoffPeers; ++i) {
        // Keep the failure count for one retry window after the deadline.
        const auto& entry = mBackoffs[i];
        const u32 age = now_ms - entry.mStartMs;
        if (entry.mInUse && age >= entry.mDurationMs &&
            age - entry.mDurationMs >= kRejoinBackoffMaxMs) {
            mBackoffs[i] = PeerBackoffRecord{};
        }
    }
}

bool PeerFloodGuard::isIpQuarantined(const char* src_ip, u32 now_ms) const FL_NO_EXCEPT {
    if (!src_ip || src_ip[0] == '\0') return false;
    for (size_t i = 0u; i < kMaxTrackedIps; ++i) {
        if (mIps[i].mInUse && mIps[i].mQuarantined && fl::strcmp(mIps[i].mIp, src_ip) == 0) {
            return static_cast<u32>(now_ms - mIps[i].mQuarantineStartMs) <
                   mIps[i].mQuarantineDurationMs;
        }
    }
    return false;
}

u8 PeerFloodGuard::quarantinedIpCount(u32 now_ms) const FL_NO_EXCEPT {
    u8 n = 0u;
    for (size_t i = 0u; i < kMaxTrackedIps; ++i) {
        if (mIps[i].mInUse && mIps[i].mQuarantined &&
            static_cast<u32>(now_ms - mIps[i].mQuarantineStartMs) < mIps[i].mQuarantineDurationMs) {
            ++n;
        }
    }
    return n;
}

// ---------------------------------------------------------------------------
// PeerHealScheduler (Periodic Autonomous Distressed-Peer Self-Heal)
// ---------------------------------------------------------------------------

void PeerHealScheduler::reset(const char* device_name, u32 now_ms) FL_NO_EXCEPT {
    for (size_t i = 0u; i < kMaxHealCooldownEntries; ++i) {
        mCooldowns[i] = CooldownEntry{};
    }
    mOnlineSinceMs = now_ms;
    mLastScanMs = now_ms;
    mStaggerMs = (hashSsidSmall(device_name ? device_name : "Node") % 31u) * 1000u;
    if (mStaggerMs > kPeerHealStaggerMaxMs) {
        mStaggerMs = kPeerHealStaggerMaxMs;
    }
    mOnline = false;
    mHasScannedOnce = false;
}

void PeerHealScheduler::onOnline(u32 now_ms) FL_NO_EXCEPT {
    if (!mOnline) {
        mOnline = true;
        mOnlineSinceMs = now_ms;
        mLastScanMs = now_ms;
        mHasScannedOnce = false;
    }
}

void PeerHealScheduler::onOffline() FL_NO_EXCEPT {
    mOnline = false;
}

bool PeerHealScheduler::shouldStartScan(u32 now_ms, bool online, bool inhibited,
                                        const Options& opts) FL_NO_EXCEPT {
    if (!online || inhibited || !opts.enable_peer_sharing || !opts.enable_periodic_peer_heal) {
        return false;
    }
    if (!mOnline) {
        onOnline(now_ms);
    }
    const u32 dwell_needed = opts.min_dwell_ms + mStaggerMs;
    if (static_cast<u32>(now_ms - mOnlineSinceMs) < dwell_needed) {
        return false;
    }
    const u32 interval = (opts.peer_heal_scan_interval_ms == 0u)
                             ? 120000u
                             : opts.peer_heal_scan_interval_ms;
    const u32 cadence = interval + mStaggerMs;
    if (!mHasScannedOnce || static_cast<u32>(now_ms - mLastScanMs) >= cadence) {
        mLastScanMs = now_ms;
        mHasScannedOnce = true;
        return true;
    }
    return false;
}

bool PeerHealScheduler::selectDistressedPeer(const PeerTable& peers, u32 now_ms,
                                             PeerInfo& out_peer) const FL_NO_EXCEPT {
    bool found = false;
    i8 best_rssi = -128;
    const PeerInfo* data = peers.data();
    for (size_t i = 0u; i < peers.count(); ++i) {
        const PeerInfo& p = data[i];
        if (!p.mNeedsWifi || p.mApSsid[0] == '\0') continue;
        if (isOnCooldown(p.mApSsid, now_ms)) continue;
        if (!found || p.mRssi > best_rssi) {
            best_rssi = p.mRssi;
            out_peer = p;
            found = true;
        }
    }
    return found;
}

void PeerHealScheduler::recordAttempt(const char* ap_ssid, bool succeeded, u32 now_ms,
                                      u32 base_cooldown_ms) FL_NO_EXCEPT {
    if (!ap_ssid || ap_ssid[0] == '\0') return;
    if (base_cooldown_ms == 0u) base_cooldown_ms = 180000u;

    size_t idx = kMaxHealCooldownEntries;
    size_t free_slot = kMaxHealCooldownEntries;
    size_t oldest = 0u;
    u32 oldest_age = 0u;
    for (size_t i = 0u; i < kMaxHealCooldownEntries; ++i) {
        if (!mCooldowns[i].mInUse) {
            if (free_slot >= kMaxHealCooldownEntries) free_slot = i;
            continue;
        }
        if (fl::strcmp(mCooldowns[i].mApSsid, ap_ssid) == 0) {
            idx = i;
            break;
        }
        const u32 age = static_cast<u32>(now_ms - mCooldowns[i].mStartMs);
        if (age >= oldest_age) {
            oldest_age = age;
            oldest = i;
        }
    }
    if (idx >= kMaxHealCooldownEntries) {
        idx = (free_slot < kMaxHealCooldownEntries) ? free_slot : oldest;
        mCooldowns[idx] = CooldownEntry{};
        mCooldowns[idx].mInUse = true;
        copyStr(mCooldowns[idx].mApSsid, sizeof(mCooldowns[idx].mApSsid), ap_ssid);
    }

    CooldownEntry& e = mCooldowns[idx];
    if (succeeded) {
        // Give healed peer one base cooldown window to join Home Wi-Fi and shut down AP
        e.mFailures = 0u;
        e.mDurationMs = base_cooldown_ms;
    } else {
        if (e.mFailures < 5u) ++e.mFailures;
        const u32 shift = (e.mFailures > 1u)
                              ? ((e.mFailures - 1u) < 3u ? static_cast<u32>(e.mFailures - 1u) : 3u)
                              : 0u;
        u32 dur = base_cooldown_ms << shift;
        if (dur > kPeerHealMaxCooldownMs || dur < base_cooldown_ms) {
            dur = kPeerHealMaxCooldownMs;
        }
        e.mDurationMs = dur;
    }
    e.mStartMs = now_ms;
}

bool PeerHealScheduler::isOnCooldown(const char* ap_ssid, u32 now_ms) const FL_NO_EXCEPT {
    if (!ap_ssid || ap_ssid[0] == '\0') return false;
    for (size_t i = 0u; i < kMaxHealCooldownEntries; ++i) {
        if (mCooldowns[i].mInUse && fl::strcmp(mCooldowns[i].mApSsid, ap_ssid) == 0) {
            return static_cast<u32>(now_ms - mCooldowns[i].mStartMs) < mCooldowns[i].mDurationMs;
        }
    }
    return false;
}

void PeerHealScheduler::prune(u32 now_ms) FL_NO_EXCEPT {
    for (size_t i = 0u; i < kMaxHealCooldownEntries; ++i) {
        // Keep the failure count for one retry window after the deadline.
        const auto& entry = mCooldowns[i];
        const u32 age = now_ms - entry.mStartMs;
        if (entry.mInUse && age >= entry.mDurationMs &&
            age - entry.mDurationMs >= kPeerHealMaxCooldownMs) {
            mCooldowns[i] = CooldownEntry{};
        }
    }
}

// ---------------------------------------------------------------------------
// Bidirectional Ephemeral Session Key Derivation & Message Authentication
// ---------------------------------------------------------------------------

bool derivePeerSessionKey(fl::span<const u8, kFleetKeyBytes> fleet_key,
                          bool has_fleet_key,
                          const char* initiator_name,
                          const char* responder_name,
                          const char* client_str,
                          const char* server_nonce,
                          const char* client_key_half,
                          const char* server_key_half,
                          fl::span<u8, kFleetKeyBytes> out_session_key) FL_NO_EXCEPT {
    if (!initiator_name || initiator_name[0] == '\0' ||
        !responder_name || responder_name[0] == '\0' ||
        !client_str || client_str[0] == '\0' ||
        !server_nonce || server_nonce[0] == '\0' ||
        !client_key_half || client_key_half[0] == '\0' ||
        !server_key_half || server_key_half[0] == '\0') {
        return false;
    }
    static constexpr u8 kOpenSeed[kFleetKeyBytes] = {
        0x24u, 0x3Fu, 0x6Au, 0x88u, 0x85u, 0xA3u, 0x08u, 0xD3u,
        0x13u, 0x19u, 0x8Au, 0x2Eu, 0x03u, 0x70u, 0x73u, 0x44u,
        0xA4u, 0x09u, 0x38u, 0x22u, 0x29u, 0x9Fu, 0x31u, 0xD0u,
        0x08u, 0x2Eu, 0xFAu, 0x98u, 0xECu, 0x4Eu, 0x6Cu, 0x89u,
    };
    const fl::span<const u8, kFleetKeyBytes> base_key =
        has_fleet_key ? fleet_key : fl::span<const u8, kFleetKeyBytes>(kOpenSeed);

    const auto runHalf = [&](const char* domain, fl::span<u8, kPeerProofBytes> dst) {
        XorMurmurState ctx;
        ctx.init(base_key);
        ctx.updateStr(domain);
        ctx.updateStr(initiator_name);
        ctx.updateStr(":");
        ctx.updateStr(responder_name);
        ctx.updateStr(":");
        ctx.updateStr(client_str);
        ctx.updateStr(":");
        ctx.updateStr(server_nonce);
        ctx.updateStr(":");
        ctx.updateStr(client_key_half);
        ctx.updateStr(":");
        ctx.updateStr(server_key_half);
        ctx.finish(dst);
    };
    runHalf("fastled-sess-a:", fl::span<u8, kPeerProofBytes>(out_session_key.data(), kPeerProofBytes));
    runHalf("fastled-sess-b:",
            fl::span<u8, kPeerProofBytes>(out_session_key.data() + kPeerProofBytes, kPeerProofBytes));
    return true;
}

bool computePeerAckProof(fl::span<const u8, kFleetKeyBytes> session_key,
                         const char* initiator_name,
                         const char* responder_name,
                         const char* server_nonce,
                         fl::span<char, kPeerProofHexLen + 1u> out_hex) FL_NO_EXCEPT {
    out_hex[0] = '\0';
    if (!initiator_name || initiator_name[0] == '\0' ||
        !responder_name || responder_name[0] == '\0' ||
        !server_nonce || server_nonce[0] == '\0') {
        return false;
    }
    XorMurmurState ctx;
    ctx.init(session_key);
    ctx.updateStr("fastled-ack-v1:");
    ctx.updateStr(initiator_name);
    ctx.updateStr(":");
    ctx.updateStr(responder_name);
    ctx.updateStr(":");
    ctx.updateStr(server_nonce);
    u8 sig[kPeerProofBytes];
    ctx.finish(fl::span<u8, kPeerProofBytes>(sig));
    const bool ok = bytesToLowerHex(fl::span<const u8>(sig, sizeof(sig)),
                                    fl::span<char>(out_hex));
    scrubMem(sig, sizeof(sig));
    return ok;
}

bool verifyPeerAckProof(fl::span<const u8, kFleetKeyBytes> session_key,
                        const char* initiator_name,
                        const char* responder_name,
                        const char* server_nonce,
                        const char* proof_hex) FL_NO_EXCEPT {
    if (!proof_hex || fl::strlen(proof_hex) != kPeerProofHexLen) return false;
    u8 provided[kPeerProofBytes];
    if (!hexToBytes(proof_hex, fl::span<u8>(provided, sizeof(provided)))) {
        return false;
    }
    char expected_hex[kPeerProofHexLen + 1u] = {};
    if (!computePeerAckProof(session_key, initiator_name, responder_name, server_nonce,
                             fl::span<char, kPeerProofHexLen + 1u>(expected_hex))) {
        scrubMem(provided, sizeof(provided));
        return false;
    }
    u8 expected[kPeerProofBytes];
    const bool ok = hexToBytes(expected_hex, fl::span<u8>(expected, sizeof(expected))) &&
                    constantTimeEquals(fl::span<const u8>(provided, sizeof(provided)),
                                       fl::span<const u8>(expected, sizeof(expected)));
    scrubMem(provided, sizeof(provided));
    scrubMem(expected, sizeof(expected));
    scrubMem(expected_hex, sizeof(expected_hex));
    return ok;
}

bool computePeerMsgProof(fl::span<const u8, kFleetKeyBytes> session_key,
                         const char* from_peer,
                         const char* to_peer,
                         u32 seq,
                         const char* payload,
                         fl::span<char, kPeerProofHexLen + 1u> out_hex) FL_NO_EXCEPT {
    out_hex[0] = '\0';
    if (!from_peer || from_peer[0] == '\0' || !to_peer || to_peer[0] == '\0' || seq == 0u) {
        return false;
    }
    char seq_str[16] = {};
    StrWriter sw(seq_str, sizeof(seq_str));
    sw.appendU32(seq);

    XorMurmurState ctx;
    ctx.init(session_key);
    ctx.updateStr("fastled-p2p-v1:");
    ctx.updateStr(from_peer);
    ctx.updateStr(":");
    ctx.updateStr(to_peer);
    ctx.updateStr(":");
    ctx.updateStr(seq_str);
    ctx.updateStr(":");
    ctx.updateStr(payload ? payload : "");
    u8 sig[kPeerProofBytes];
    ctx.finish(fl::span<u8, kPeerProofBytes>(sig));
    const bool ok = bytesToLowerHex(fl::span<const u8>(sig, sizeof(sig)),
                                    fl::span<char>(out_hex));
    scrubMem(sig, sizeof(sig));
    return ok;
}

bool verifyPeerMsgProof(fl::span<const u8, kFleetKeyBytes> session_key,
                        const char* from_peer,
                        const char* to_peer,
                        u32 seq,
                        const char* payload,
                        const char* proof_hex) FL_NO_EXCEPT {
    if (!proof_hex || fl::strlen(proof_hex) != kPeerProofHexLen) return false;
    u8 provided[kPeerProofBytes];
    if (!hexToBytes(proof_hex, fl::span<u8>(provided, sizeof(provided)))) {
        return false;
    }
    char expected_hex[kPeerProofHexLen + 1u] = {};
    if (!computePeerMsgProof(session_key, from_peer, to_peer, seq, payload,
                             fl::span<char, kPeerProofHexLen + 1u>(expected_hex))) {
        scrubMem(provided, sizeof(provided));
        return false;
    }
    u8 expected[kPeerProofBytes];
    const bool ok = hexToBytes(expected_hex, fl::span<u8>(expected, sizeof(expected))) &&
                    constantTimeEquals(fl::span<const u8>(provided, sizeof(provided)),
                                       fl::span<const u8>(expected, sizeof(expected)));
    scrubMem(provided, sizeof(provided));
    scrubMem(expected, sizeof(expected));
    scrubMem(expected_hex, sizeof(expected_hex));
    return ok;
}

// ---------------------------------------------------------------------------
// Unified LAN UDP P2P Packet Codec (fl_peer / fl_chal / fl_resp / fl_ack / fl_msg)
// ---------------------------------------------------------------------------

size_t formatPeerChallengeUdp(const char* from_peer, const char* to_peer,
                              const char* client_str, const char* client_key_half,
                              char* out, size_t cap) FL_NO_EXCEPT {
    StrWriter w(out, cap);
    w.appendStr("{\"v\":1,\"t\":\"fl_chal\",\"from\":");
    w.appendJsonString(from_peer ? from_peer : "");
    w.appendStr(",\"to\":");
    w.appendJsonString(to_peer ? to_peer : "");
    w.appendStr(",\"c\":");
    w.appendJsonString(client_str ? client_str : "");
    w.appendStr(",\"k\":");
    w.appendJsonString(client_key_half ? client_key_half : "");
    w.appendChar('}');
    return w.len();
}

size_t formatPeerResponseUdp(const char* from_peer, const char* to_peer,
                             const char* client_str, const char* server_nonce,
                             const char* server_key_half, const char* proof_hex,
                             char* out, size_t cap) FL_NO_EXCEPT {
    const bool has_proof = (proof_hex && proof_hex[0] != '\0');
    StrWriter w(out, cap);
    w.appendStr("{\"v\":1,\"t\":\"fl_resp\",\"from\":");
    w.appendJsonString(from_peer ? from_peer : "");
    w.appendStr(",\"to\":");
    w.appendJsonString(to_peer ? to_peer : "");
    w.appendStr(",\"c\":");
    w.appendJsonString(client_str ? client_str : "");
    w.appendStr(",\"n\":");
    w.appendJsonString(server_nonce ? server_nonce : "");
    w.appendStr(",\"k\":");
    w.appendJsonString(server_key_half ? server_key_half : "");
    w.appendStr(",\"auth\":");
    w.appendJsonString(has_proof ? "xor-murmur3" : "none");
    w.appendStr(",\"p\":");
    w.appendJsonString(has_proof ? proof_hex : "");
    w.appendChar('}');
    return w.len();
}

size_t formatPeerAckUdp(const char* from_peer, const char* to_peer,
                        const char* server_nonce, const char* ack_proof_hex,
                        char* out, size_t cap) FL_NO_EXCEPT {
    StrWriter w(out, cap);
    w.appendStr("{\"v\":1,\"t\":\"fl_ack\",\"from\":");
    w.appendJsonString(from_peer ? from_peer : "");
    w.appendStr(",\"to\":");
    w.appendJsonString(to_peer ? to_peer : "");
    w.appendStr(",\"n\":");
    w.appendJsonString(server_nonce ? server_nonce : "");
    w.appendStr(",\"p\":");
    w.appendJsonString(ack_proof_hex ? ack_proof_hex : "");
    w.appendChar('}');
    return w.len();
}

size_t formatPeerMessageUdp(const char* from_peer, const char* to_peer,
                            u32 seq, const char* payload, const char* proof_hex,
                            char* out, size_t cap) FL_NO_EXCEPT {
    StrWriter w(out, cap);
    const bool ok =
        w.appendStr("{\"v\":1,\"t\":\"fl_msg\",\"from\":") &&
        w.appendJsonString(from_peer ? from_peer : "") &&
        w.appendStr(",\"to\":") &&
        w.appendJsonString(to_peer ? to_peer : "") &&
        w.appendStr(",\"seq\":") && w.appendU32(seq) &&
        w.appendStr(",\"d\":") &&
        w.appendJsonString(payload ? payload : "") &&
        w.appendStr(",\"p\":") &&
        w.appendJsonString(proof_hex ? proof_hex : "") && w.appendChar('}');
    return ok ? w.len() : 0u;
}

size_t formatPeerControlUdp(const char* type_tag, const char* from_peer,
                            const char* to_peer, const char* reason,
                            char* out, size_t cap) FL_NO_EXCEPT {
    StrWriter w(out, cap);
    w.appendStr("{\"v\":1,\"t\":");
    w.appendJsonString(type_tag ? type_tag : "fl_rekey");
    w.appendStr(",\"from\":");
    w.appendJsonString(from_peer ? from_peer : "");
    w.appendStr(",\"to\":");
    w.appendJsonString(to_peer ? to_peer : "");
    if (reason && reason[0] != '\0') {
        w.appendStr(",\"d\":");
        w.appendJsonString(reason);
    }
    w.appendChar('}');
    return w.len();
}

bool parsePeerPacket(fl::span<const u8> payload, PeerPacket& out) FL_NO_EXCEPT {
    out = PeerPacket{};
    if (payload.empty()) return false;
    const char* raw = static_cast<const char*>(static_cast<const void*>(payload.data()));
    JsonScanner sc(raw, payload.size());
    if (!sc.consume('\x7b')) return false;
    bool trunc = false;
    if (!sc.consume('\x7d')) {
        while (true) {
            char key[16] = {};
            if (!sc.readString(key, sizeof(key), trunc) || !sc.consume(':')) return false;
            if (fl::strcmp(key, "t") == 0) {
                char tag[16] = {};
                if (!sc.readString(tag, sizeof(tag), trunc)) return false;
                if (fl::strcmp(tag, "fl_peer") == 0) {
                    out.mType = PeerPacketType::BEACON;
                } else if (fl::strcmp(tag, "fl_chal") == 0) {
                    out.mType = PeerPacketType::CHALLENGE;
                } else if (fl::strcmp(tag, "fl_resp") == 0) {
                    out.mType = PeerPacketType::RESPONSE;
                } else if (fl::strcmp(tag, "fl_ack") == 0) {
                    out.mType = PeerPacketType::ACK;
                } else if (fl::strcmp(tag, "fl_msg") == 0) {
                    out.mType = PeerPacketType::MESSAGE;
                } else if (fl::strcmp(tag, "fl_rekey") == 0) {
                    out.mType = PeerPacketType::REKEY;
                } else if (fl::strcmp(tag, "fl_deny") == 0) {
                    out.mType = PeerPacketType::DENY;
                }
            } else if (fl::strcmp(key, "name") == 0 || fl::strcmp(key, "from") == 0) {
                if (!sc.readString(out.mFrom, sizeof(out.mFrom), trunc)) return false;
            } else if (fl::strcmp(key, "to") == 0) {
                if (!sc.readString(out.mTo, sizeof(out.mTo), trunc)) return false;
            } else if (fl::strcmp(key, "ip") == 0) {
                if (!sc.readString(out.mIp, sizeof(out.mIp), trunc)) return false;
            } else if (fl::strcmp(key, "c") == 0) {
                if (!sc.readString(out.mClient, sizeof(out.mClient), trunc)) return false;
            } else if (fl::strcmp(key, "n") == 0) {
                if (!sc.readString(out.mNonce, sizeof(out.mNonce), trunc) || trunc) return false;
            } else if (fl::strcmp(key, "k") == 0) {
                if (!sc.readString(out.mKeyHalf, sizeof(out.mKeyHalf), trunc) || trunc) return false;
            } else if (fl::strcmp(key, "auth") == 0) {
                char mode[24] = {};
                if (!sc.readString(mode, sizeof(mode), trunc)) return false;
                out.mHasAuth = (fl::strcmp(mode, "xor-murmur3") == 0);
            } else if (fl::strcmp(key, "p") == 0) {
                if (!sc.readString(out.mProof, sizeof(out.mProof), trunc) || trunc) return false;
            } else if (fl::strcmp(key, "d") == 0) {
                if (!sc.readString(out.mPayload, sizeof(out.mPayload), trunc) || trunc) return false;
            } else if (fl::strcmp(key, "seq") == 0) {
                i64 v = 0;
                if (!sc.readInt(v) || v < 0 || v > 0xFFFFFFFFll) return false;
                out.mSeq = static_cast<u32>(v);
            } else if (fl::strcmp(key, "rssi") == 0) {
                i64 r = 0;
                if (!sc.readInt(r)) return false;
                if (r < -127) r = -127;
                if (r > 0) r = 0;
                out.mRssi = static_cast<i8>(r);
            } else {
                if (!sc.skipValue()) return false;
            }
            if (sc.consume('\x7d')) break;
            if (!sc.consume(',')) return false;
        }
    }
    return out.mType != PeerPacketType::UNKNOWN && out.mFrom[0] != '\0';
}

const char* portalHtml() FL_NO_EXCEPT {
    return portalHtmlSpan().data();
}

size_t portalHtmlLen() FL_NO_EXCEPT {
    return portalHtmlSpan().size();
}

// ---------------------------------------------------------------------------
// 802.11 SSID Bulletin-Board "Punch-Through" Broadcast Beacon (`FLB1-*`)
// and Single-SoftAP Time-Sliced Multiplexer
// ---------------------------------------------------------------------------

namespace {

inline char bulletinOpToChar(BulletinOp op) FL_NO_EXCEPT {
    switch (op) {
        case BulletinOp::SOS_NEED_CREDS: return 'S';
        case BulletinOp::CREDS_READY: return 'R';
        case BulletinOp::RECONNECT_NUDGE: return 'N';
        case BulletinOp::BULLETIN_CHECK: return 'B';
        default: return '\0';
    }
}

inline BulletinOp charToBulletinOp(char c) FL_NO_EXCEPT {
    switch (c) {
        case 'S': return BulletinOp::SOS_NEED_CREDS;
        case 'R': return BulletinOp::CREDS_READY;
        case 'N': return BulletinOp::RECONNECT_NUDGE;
        case 'B': return BulletinOp::BULLETIN_CHECK;
        default: return BulletinOp::UNKNOWN;
    }
}

inline bool parseHexU16(const char* s, u16& out) FL_NO_EXCEPT {
    if (!s) return false;
    u16 v = 0u;
    for (size_t i = 0u; i < 4u; ++i) {
        const int d = hexDigit(s[i]);
        if (d < 0) return false;
        v = static_cast<u16>((v << 4) | static_cast<u16>(d));
    }
    out = v;
    return true;
}

inline void writeHexU16(u16 v, char* dst) FL_NO_EXCEPT {
    static constexpr char kHex[] = "0123456789abcdef";
    dst[0] = kHex[(v >> 12) & 0x0Fu];
    dst[1] = kHex[(v >> 8) & 0x0Fu];
    dst[2] = kHex[(v >> 4) & 0x0Fu];
    dst[3] = kHex[v & 0x0Fu];
}

void computeBulletinTagHex(fl::span<const u8, kFleetKeyBytes> fleet_key,
                           BulletinOp op, u16 seq, u16 src_hash, u16 arg,
                           fl::span<char, 9u> out_tag) FL_NO_EXCEPT {
    char msg[32] = {};
    msg[0] = 'f';
    msg[1] = 'l';
    msg[2] = 'b';
    msg[3] = '1';
    msg[4] = ':';
    msg[5] = bulletinOpToChar(op);
    msg[6] = ':';
    writeHexU16(seq, msg + 7);
    msg[11] = ':';
    writeHexU16(src_hash, msg + 12);
    msg[16] = ':';
    writeHexU16(arg, msg + 17);
    msg[21] = '\0';

    u8 digest[kPeerProofBytes] = {};
    xorMurmurHash128(
        fleet_key,
        fl::span<const u8>(static_cast<const u8*>(static_cast<const void*>(msg)), 21u),
        fl::span<u8, kPeerProofBytes>(digest));
    // Encode first 4 bytes (32 bits -> 8 lowercase hex chars)
    bytesToLowerHex(fl::span<const u8>(digest, 4u), fl::span<char>(out_tag));
    scrubMem(digest, sizeof(digest));
}

}  // namespace

u16 bulletinNodeHash(const char* device_name) FL_NO_EXCEPT {
    char clean[25] = {};
    sanitizeDeviceName(device_name, clean, sizeof(clean));
    const u32 h = hashSsidSmall(clean);
    const u16 fold = static_cast<u16>((h ^ (h >> 16)) & 0xFFFFu);
    return (fold == 0u) ? 1u : fold;
}

bool isBulletinSsid(const char* ssid) FL_NO_EXCEPT {
    if (!ssid) return false;
    return fl::strncmp(ssid, kBulletinSsidPrefix, 5u) == 0;
}

size_t formatBulletinSsid(BulletinOp op, u16 seq, u16 source_hash, u16 arg,
                          fl::span<const u8, kFleetKeyBytes> fleet_key,
                          bool has_fleet_key,
                          char* out, size_t cap) FL_NO_EXCEPT {
    constexpr size_t kTotalLen = 29u;
    if (!out || cap <= kTotalLen) {
        if (out && cap > 0u) out[0] = '\0';
        return 0u;
    }
    const char opc = bulletinOpToChar(op);
    if (opc == '\0' || source_hash == 0u) {
        out[0] = '\0';
        return 0u;
    }
    // Control opcodes require a fleet key so forged beacons are never generated
    if (!has_fleet_key && op != BulletinOp::SOS_NEED_CREDS) {
        out[0] = '\0';
        return 0u;
    }

    char tag[9] = "00000000";
    if (has_fleet_key) {
        computeBulletinTagHex(fleet_key, op, seq, source_hash, arg,
                              fl::span<char, 9u>(tag));
    }

    // Format: FLB1-<O><SSSS>-<NNNN>-<TTTTTTTT>-<AAAA> (29 chars)
    fl::memcpy(out, kBulletinSsidPrefix, 5u);
    out[5] = opc;
    writeHexU16(seq, out + 6);
    out[10] = '-';
    writeHexU16(source_hash, out + 11);
    out[15] = '-';
    fl::memcpy(out + 16, tag, 8u);
    out[24] = '-';
    writeHexU16(arg, out + 25);
    out[29] = '\0';
    return kTotalLen;
}

bool parseBulletinSsid(const char* ssid, i8 rssi, BulletinMessage& out) FL_NO_EXCEPT {
    out = BulletinMessage{};
    if (!ssid || !isBulletinSsid(ssid)) return false;
    if (fl::strlen(ssid) != 29u) return false;
    if (ssid[10] != '-' || ssid[15] != '-' || ssid[24] != '-') return false;

    const BulletinOp op = charToBulletinOp(ssid[5]);
    if (op == BulletinOp::UNKNOWN) return false;

    u16 seq = 0u;
    u16 src = 0u;
    u16 arg = 0u;
    if (!parseHexU16(ssid + 6, seq) || !parseHexU16(ssid + 11, src) ||
        !parseHexU16(ssid + 25, arg)) {
        return false;
    }
    if (src == 0u) return false;

    for (size_t i = 0u; i < 8u; ++i) {
        const char c = ssid[16u + i];
        if (hexDigit(c) < 0) return false;
        out.mTagHex[i] = toLowerAscii(c);
    }
    out.mTagHex[8] = '\0';

    out.mOp = op;
    out.mSeq = seq;
    out.mSourceHash = src;
    out.mArg = arg;
    out.mRssi = rssi;
    out.mAuthenticated = false;
    return true;
}

bool verifyBulletinSignature(fl::span<const u8, kFleetKeyBytes> fleet_key,
                             const BulletinMessage& msg) FL_NO_EXCEPT {
    if (msg.mOp == BulletinOp::UNKNOWN || msg.mSourceHash == 0u) return false;
    char expected[9] = {};
    computeBulletinTagHex(fleet_key, msg.mOp, msg.mSeq, msg.mSourceHash, msg.mArg,
                          fl::span<char, 9u>(expected));
    const bool ok = constantTimeEquals(
        fl::span<const u8>(static_cast<const u8*>(static_cast<const void*>(expected)), 8u),
        fl::span<const u8>(static_cast<const u8*>(static_cast<const void*>(msg.mTagHex)), 8u));
    scrubMem(expected, sizeof(expected));
    return ok;
}

void BulletinInbox::beginScan() FL_NO_EXCEPT {
    mAuthScanAccepted = 0u;
    mOpenScanAccepted = 0u;
}

void BulletinInbox::clear() FL_NO_EXCEPT {
    for (size_t i = 0u; i < kMaxBulletinDedup; ++i) {
        mAuthDedup[i] = DedupEntry{};
        mOpenDedup[i] = DedupEntry{};
    }
    mAuthScanAccepted = 0u;
    mOpenScanAccepted = 0u;
    mLastNudgeMs = 0u;
    mHasExecutedNudge = false;
}

bool BulletinInbox::checkAndRecordDedup(fl::span<DedupEntry> table, u16 src_hash,
                                        u16 seq, u32 now_ms) FL_NO_EXCEPT {
    const size_t cap = table.size();
    size_t match = cap;
    size_t free_slot = cap;
    size_t oldest_slot = 0u;
    u32 oldest_age = 0u;
    for (size_t i = 0u; i < cap; ++i) {
        if (table[i].mInUse &&
            static_cast<u32>(now_ms - table[i].mLastSeenMs) >= kBulletinDedupExpiryMs) {
            table[i] = DedupEntry{};
        }
        if (table[i].mInUse) {
            if (table[i].mSourceHash == src_hash) {
                match = i;
                break;
            }
            const u32 age = static_cast<u32>(now_ms - table[i].mLastSeenMs);
            if (age >= oldest_age) {
                oldest_age = age;
                oldest_slot = i;
            }
        } else if (free_slot >= cap) {
            free_slot = i;
        }
    }

    if (match < cap) {
        // Unsigned modular wraparound delta: accept strictly forward steps in [1, 32767]
        const u16 diff = static_cast<u16>(seq - table[match].mLastSeq);
        if (diff == 0u || diff >= 0x8000u) {
            return false;  // Duplicate or replayed sequence number
        }
        table[match].mLastSeq = seq;
        table[match].mLastSeenMs = now_ms;
    } else {
        const size_t dst = (free_slot < cap) ? free_slot : oldest_slot;
        table[dst].mSourceHash = src_hash;
        table[dst].mLastSeq = seq;
        table[dst].mLastSeenMs = now_ms;
        table[dst].mInUse = true;
    }
    return true;
}

bool BulletinInbox::accept(BulletinMessage& msg, u16 own_hash,
                           fl::span<const u8, kFleetKeyBytes> fleet_key,
                           bool has_fleet_key, u32 now_ms) FL_NO_EXCEPT {
    if (msg.mOp == BulletinOp::UNKNOWN || msg.mSourceHash == 0u) return false;
    // Ignore self-echo beacons
    if (own_hash != 0u && msg.mSourceHash == own_hash) return false;

    // Authenticate against fleet key BEFORE touching budgets or dedup tables
    const bool sig_ok = has_fleet_key && verifyBulletinSignature(fleet_key, msg);
    msg.mAuthenticated = sig_ok;
    if (msg.mOp != BulletinOp::SOS_NEED_CREDS && !sig_ok) {
        // Active control/alert opcodes FAIL CLOSED without valid fleet signature
        return false;
    }

    // Target filtering for directed rescue opcodes (0x0000 = fleet-wide broadcast)
    if (msg.mOp == BulletinOp::RECONNECT_NUDGE || msg.mOp == BulletinOp::CREDS_READY) {
        if (msg.mArg != 0u && own_hash != 0u && msg.mArg != own_hash) {
            return false;
        }
    }

    // Strictly isolate per-scan flood budget & dedup table between fleet-signed
    // bulletins and unauthenticated open SOS discovery beacons so spoofed
    // FLB1-S... spam can never starve or evict signed control sequence state!
    u8& budget = sig_ok ? mAuthScanAccepted : mOpenScanAccepted;
    if (budget >= kMaxBulletinsPerScan) return false;

    fl::span<DedupEntry> dedup = sig_ok
                                     ? fl::span<DedupEntry>(mAuthDedup, kMaxBulletinDedup)
                                     : fl::span<DedupEntry>(mOpenDedup, kMaxBulletinDedup);
    if (!checkAndRecordDedup(dedup, msg.mSourceHash, msg.mSeq, now_ms)) {
        return false;
    }

    ++budget;
    return true;
}

bool BulletinInbox::canExecuteNudge(u32 now_ms, u32 cooldown_ms) const FL_NO_EXCEPT {
    if (!mHasExecutedNudge) return true;
    return static_cast<u32>(now_ms - mLastNudgeMs) >= cooldown_ms;
}

void BulletinInbox::recordNudgeExecuted(u32 now_ms) FL_NO_EXCEPT {
    mLastNudgeMs = now_ms;
    mHasExecutedNudge = true;
}

SoftApRole SoftApBeaconMux::activeRole() const FL_NO_EXCEPT {
    return mRole;
}

void SoftApBeaconMux::reset(u32 now_ms) FL_NO_EXCEPT {
    mRole = SoftApRole::SETUP_PORTAL;
    mRoleStartMs = now_ms;
}

bool SoftApBeaconMux::tick(u32 now_ms, bool portal_active, u8 ap_sta_count, bool http_busy,
                           u32 portal_window_ms, u32 bulletin_window_ms) FL_NO_EXCEPT {
    if (!portal_active) {
        const bool changed = (mRole != SoftApRole::SETUP_PORTAL);
        mRole = SoftApRole::SETUP_PORTAL;
        mRoleStartMs = now_ms;
        return changed;
    }

    // Hard anti-wedge rule: NEVER leave SETUP_PORTAL while a phone or sibling
    // is connected to the AP or actively interacting over HTTP!
    if (mRole == SoftApRole::SETUP_PORTAL) {
        if (ap_sta_count > 0u || http_busy) {
            mRoleStartMs = now_ms;
            return false;
        }
        if (portal_window_ms > 0u &&
            static_cast<u32>(now_ms - mRoleStartMs) >= portal_window_ms) {
            mRole = SoftApRole::SOS_BULLETIN;
            mRoleStartMs = now_ms;
            return true;
        }
        return false;
    }

    // In SOS_BULLETIN slot: return cleanly to SETUP_PORTAL once window elapses
    if (bulletin_window_ms == 0u ||
        static_cast<u32>(now_ms - mRoleStartMs) >= bulletin_window_ms) {
        mRole = SoftApRole::SETUP_PORTAL;
        mRoleStartMs = now_ms;
        return true;
    }
    return false;
}

}  // namespace wifi_portal
}  // namespace net
}  // namespace fl
