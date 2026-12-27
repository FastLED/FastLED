// IWYU pragma: private

/// @file fl/net/wifi_portal/protocol.cpp.hpp
/// @brief Pure C++ protocol, DNS captive-portal responder, HTTP parser,
///        JSON codec, CRC32 multi-Wi-Fi CredentialTable, literature-backed
///        RoamController (EWMA + dwell + 3GPP Event A3 hysteresis/TTT +
///        sliding-window anti-flap), fleet PeerTable, CredentialTxn, and
///        embedded HTML UI for fl::net::WifiPortal.

#include "fl/net/wifi_portal/protocol.h"

#include "fl/stl/cstring.h"
#include "fl/stl/noexcept.h"
#include "fl/stl/stdint.h"

namespace fl {
namespace net {
namespace wifi_portal {

namespace {

constexpr u32 kCredBlobMagic = 0x464C5731u;  // "FLW1"
constexpr u8 kCredBlobVersion = 1u;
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
                        if (mPos + 4u > mLen) return false;
                        const int h0 = hexDigit(mData[mPos]);
                        const int h1 = hexDigit(mData[mPos + 1u]);
                        const int h2 = hexDigit(mData[mPos + 2u]);
                        const int h3 = hexDigit(mData[mPos + 3u]);
                        if (h0 < 0 || h1 < 0 || h2 < 0 || h3 < 0) return false;
                        mPos += 4u;
                        const u32 cp = (static_cast<u32>(h0) << 12) |
                                       (static_cast<u32>(h1) << 8) |
                                       (static_cast<u32>(h2) << 4) |
                                       static_cast<u32>(h3);
                        decoded = (cp > 0u && cp < 0x80u) ? static_cast<char>(cp) : '?';
                        break;
                    }
                    default: return false;
                }
            }
            if (out && cap > 0u) {
                if (w + 1u < cap) {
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
        "<label class=chk><input id=share type=checkbox checked>Share with nearby FastLED devices automatically</label>"
        "<button id=saveBtn onclick='doSave()'>Connect &amp; Share</button>"
        "<div class=msg id=out></div></div>"
        "<div class=card><h2>Saved Networks</h2><div id=saved class=dim>Loading...</div></div>"
        "<div class=card><h2>Nearby FastLED Fleet</h2><div id=peers class=dim>Scanning for siblings...</div></div></div>"
        "<script>"
        "const $=id=>document.getElementById(id);"
        "function esc(s){return String(s||'').replace(/[&<>\"']/g,c=>({'&':'&amp;','<':'&lt;','>':'&gt;','\"':'&quot;',\"'\":'&#39;'}[c]));}"
        "async function refreshStatus(){"
        "try{const r=await fetch('/api/status');const d=await r.json();"
        "$('dev').textContent='FastLED · '+(d.device||'Device');"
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
        "try{const r=await fetch('/api/scan');const d=await r.json();"
        "const box=$('nets');box.innerHTML='';"
        "(d.nets||[]).forEach(n=>{const b=document.createElement('div');b.className='net';"
        "b.innerHTML='<span>'+esc(n.ssid)+'</span><span class=dim>'+(n.open?'Open':'WPA')+' · '+n.rssi+' dBm</span>';"
        "b.onclick=()=>{$('ssid').value=n.ssid;$('pass').focus();};box.appendChild(b);});"
        "const pb=$('peers');const sibs=d.siblings||[];"
        "pb.innerHTML=sibs.length?sibs.map(s=>'<div class=net><span>'+esc(s.name)+'</span><span class=dim>'+(s.needs_wifi?'Needs Wi-Fi':'Online '+esc(s.ip||''))+' · '+s.rssi+' dBm</span></div>').join(''):'No other FastLED devices detected nearby.';"
        "}catch(e){$('nets').textContent='Scan failed';}"
        "$('scanBtn').disabled=false;$('scanBtn').textContent='Scan 2.4 GHz Networks';}"
        "async function doSave(){const ssid=$('ssid').value.trim();const pass=$('pass').value;const priority=parseInt($('prio').value,10)||150;"
        "if(!ssid){$('out').textContent='Enter a Wi-Fi SSID first.';return;}"
        "$('saveBtn').disabled=true;$('out').textContent='Testing credentials in RAM (safe rollback if wrong)...';"
        "try{const r=await fetch('/api/wifi',{method:'POST',headers:{'Content-Type':'application/json'},"
        "body:JSON.stringify({ssid,pass,priority,share:$('share').checked})});const d=await r.json();"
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
        // Anti-brick eviction: NEVER evict `mLastGood`; evict lowest-priority non-last-good slot
        size_t victim = kMaxSavedNetworks;
        u8 min_prio = 255u;
        for (size_t i = 0u; i < mCount; ++i) {
            if (mEntries[i].mLastGood) continue;
            if (victim >= kMaxSavedNetworks || mEntries[i].mPriority <= min_prio) {
                min_prio = mEntries[i].mPriority;
                victim = i;
            }
        }
        if (victim >= kMaxSavedNetworks) {
            victim = mCount - 1u;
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

size_t CredentialTable::copyInfo(fl::span<SavedNetworkInfo> out,
                                 u32 now_ms) const FL_NO_EXCEPT {
    if (out.empty()) return 0u;
    const size_t n = mCount < out.size() ? mCount : out.size();
    for (size_t i = 0u; i < n; ++i) {
        SavedNetworkInfo info;
        copyStr(info.mSsid, sizeof(info.mSsid), mEntries[i].mSsid);
        info.mPriority = mEntries[i].mPriority;
        info.mLastGood = mEntries[i].mLastGood;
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
        out[off + 99u] = mEntries[i].mLastGood ? 1u : 0u;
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
    if (blob[4] != kCredBlobVersion) return false;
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
        const bool last_good = (blob[off + 99u] & 1u) != 0u;
        upsert(ssid, pass, prio, last_good);
        scrubMem(pass, sizeof(pass));
        off += kEntrySize;
    }
    return true;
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
                                           u32 window_ms) const FL_NO_EXCEPT {
    if (max_switches == 0u) return true;
    u8 recent = 0u;
    for (size_t i = 0u; i < mSwitchHistoryCount; ++i) {
        if (static_cast<u32>(now_ms - mSwitchHistoryMs[i]) < window_ms) {
            ++recent;
        }
    }
    return recent >= max_switches;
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
        if (fl::strcmp(mPeers[i].mName, name) == 0) {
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
// Portable Zero-Heap SHA-256 (FIPS 180-4) & HMAC-SHA256 (RFC 2104)
// ---------------------------------------------------------------------------

namespace {

inline u32 rotr32(u32 x, u32 n) FL_NO_EXCEPT {
    return (x >> n) | (x << (32u - n));
}

struct Sha256State {
    u32 mH[8];
    u8 mBuf[64];
    u64 mTotalBytes;
    size_t mBufLen;

    void init() FL_NO_EXCEPT {
        mH[0] = 0x6a09e667u;
        mH[1] = 0xbb67ae85u;
        mH[2] = 0x3c6ef372u;
        mH[3] = 0xa54ff53au;
        mH[4] = 0x510e527fu;
        mH[5] = 0x9b05688cu;
        mH[6] = 0x1f83d9abu;
        mH[7] = 0x5be0cd19u;
        mTotalBytes = 0u;
        mBufLen = 0u;
    }

    void compress(fl::span<const u8, 64> block) FL_NO_EXCEPT {
        static constexpr u32 kK[64] = {
            0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u,
            0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
            0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u,
            0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
            0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu,
            0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
            0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u,
            0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
            0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u,
            0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
            0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u,
            0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
            0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u,
            0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
            0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u,
            0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u,
        };
        u32 w[64];
        for (size_t i = 0u; i < 16u; ++i) {
            const size_t j = i * 4u;
            w[i] = (static_cast<u32>(block[j]) << 24) |
                   (static_cast<u32>(block[j + 1u]) << 16) |
                   (static_cast<u32>(block[j + 2u]) << 8) |
                   static_cast<u32>(block[j + 3u]);
        }
        for (size_t i = 16u; i < 64u; ++i) {
            const u32 s0 = rotr32(w[i - 15u], 7u) ^ rotr32(w[i - 15u], 18u) ^ (w[i - 15u] >> 3);
            const u32 s1 = rotr32(w[i - 2u], 17u) ^ rotr32(w[i - 2u], 19u) ^ (w[i - 2u] >> 10);
            w[i] = w[i - 16u] + s0 + w[i - 7u] + s1;
        }
        u32 a = mH[0], b = mH[1], c = mH[2], d = mH[3];
        u32 e = mH[4], f = mH[5], g = mH[6], h = mH[7];
        for (size_t i = 0u; i < 64u; ++i) {
            const u32 s1 = rotr32(e, 6u) ^ rotr32(e, 11u) ^ rotr32(e, 25u);
            const u32 ch = (e & f) ^ ((~e) & g);
            const u32 t1 = h + s1 + ch + kK[i] + w[i];
            const u32 s0 = rotr32(a, 2u) ^ rotr32(a, 13u) ^ rotr32(a, 22u);
            const u32 maj = (a & b) ^ (a & c) ^ (b & c);
            const u32 t2 = s0 + maj;
            h = g;
            g = f;
            f = e;
            e = d + t1;
            d = c;
            c = b;
            b = a;
            a = t1 + t2;
        }
        mH[0] += a;
        mH[1] += b;
        mH[2] += c;
        mH[3] += d;
        mH[4] += e;
        mH[5] += f;
        mH[6] += g;
        mH[7] += h;
        scrubMem(w, sizeof(w));
    }

    void update(fl::span<const u8> data) FL_NO_EXCEPT {
        size_t pos = 0u;
        mTotalBytes += data.size();
        if (mBufLen > 0u) {
            const size_t need = 64u - mBufLen;
            const size_t take = data.size() < need ? data.size() : need;
            fl::memcpy(mBuf + mBufLen, data.data(), take);
            mBufLen += take;
            pos += take;
            if (mBufLen == 64u) {
                compress(fl::span<const u8, 64>(mBuf));
                mBufLen = 0u;
            }
        }
        while (pos + 64u <= data.size()) {
            compress(fl::span<const u8, 64>(data.data() + pos, 64u));
            pos += 64u;
        }
        if (pos < data.size()) {
            const size_t rem = data.size() - pos;
            fl::memcpy(mBuf, data.data() + pos, rem);
            mBufLen = rem;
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

    void finish(fl::span<u8, kFleetKeyBytes> out) FL_NO_EXCEPT {
        const u64 bit_len = mTotalBytes * 8u;
        mBuf[mBufLen++] = 0x80u;
        if (mBufLen > 56u) {
            while (mBufLen < 64u) mBuf[mBufLen++] = 0u;
            compress(fl::span<const u8, 64>(mBuf));
            mBufLen = 0u;
        }
        while (mBufLen < 56u) mBuf[mBufLen++] = 0u;
        for (int i = 7; i >= 0; --i) {
            mBuf[mBufLen++] = static_cast<u8>((bit_len >> (static_cast<u32>(i) * 8u)) & 0xFFu);
        }
        compress(fl::span<const u8, 64>(mBuf));
        for (size_t i = 0u; i < 8u; ++i) {
            out[i * 4u] = static_cast<u8>((mH[i] >> 24) & 0xFFu);
            out[i * 4u + 1u] = static_cast<u8>((mH[i] >> 16) & 0xFFu);
            out[i * 4u + 2u] = static_cast<u8>((mH[i] >> 8) & 0xFFu);
            out[i * 4u + 3u] = static_cast<u8>(mH[i] & 0xFFu);
        }
        scrubMem(mBuf, sizeof(mBuf));
        scrubMem(mH, sizeof(mH));
    }
};

struct HmacSha256State {
    Sha256State mInner;
    u8 mOpad[64];

    void init(fl::span<const u8> key) FL_NO_EXCEPT {
        u8 k0[64] = {};
        if (key.size() > 64u) {
            sha256(key, fl::span<u8, kFleetKeyBytes>(k0, kFleetKeyBytes));
        } else if (!key.empty()) {
            fl::memcpy(k0, key.data(), key.size());
        }
        u8 ipad[64];
        for (size_t i = 0u; i < 64u; ++i) {
            ipad[i] = static_cast<u8>(k0[i] ^ 0x36u);
            mOpad[i] = static_cast<u8>(k0[i] ^ 0x5Cu);
        }
        mInner.init();
        mInner.update(fl::span<const u8>(ipad, sizeof(ipad)));
        scrubMem(k0, sizeof(k0));
        scrubMem(ipad, sizeof(ipad));
    }

    void update(fl::span<const u8> data) FL_NO_EXCEPT {
        mInner.update(data);
    }

    void updateStr(const char* s) FL_NO_EXCEPT {
        mInner.updateStr(s);
    }

    void finish(fl::span<u8, kFleetKeyBytes> out) FL_NO_EXCEPT {
        u8 inner_hash[kFleetKeyBytes];
        mInner.finish(fl::span<u8, kFleetKeyBytes>(inner_hash));
        Sha256State outer;
        outer.init();
        outer.update(fl::span<const u8>(mOpad, sizeof(mOpad)));
        outer.update(fl::span<const u8>(inner_hash, sizeof(inner_hash)));
        outer.finish(out);
        scrubMem(inner_hash, sizeof(inner_hash));
        scrubMem(mOpad, sizeof(mOpad));
    }
};

}  // namespace

void sha256(fl::span<const u8> data, fl::span<u8, kFleetKeyBytes> out) FL_NO_EXCEPT {
    Sha256State ctx;
    ctx.init();
    ctx.update(data);
    ctx.finish(out);
}

void hmacSha256(fl::span<const u8> key, fl::span<const u8> data,
                fl::span<u8, kFleetKeyBytes> out) FL_NO_EXCEPT {
    HmacSha256State ctx;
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
    sha256(fl::span<const u8>(
               static_cast<const u8*>(static_cast<const void*>(token)), len),
           out_key);
    return true;
}

bool computeChallengeProof(fl::span<const u8, kFleetKeyBytes> key,
                           const char* device_name,
                           const char* client_str,
                           fl::span<char, kFleetKeyHexLen + 1u> out_hex) FL_NO_EXCEPT {
    out_hex[0] = '\0';
    if (!device_name || device_name[0] == '\0' || !client_str || client_str[0] == '\0') {
        return false;
    }
    HmacSha256State ctx;
    ctx.init(fl::span<const u8>(key));
    ctx.updateStr("fastled-peer-v1:");
    ctx.updateStr(device_name);
    ctx.updateStr(":");
    ctx.updateStr(client_str);
    u8 mac[kFleetKeyBytes];
    ctx.finish(fl::span<u8, kFleetKeyBytes>(mac));
    const bool ok = bytesToLowerHex(fl::span<const u8>(mac, sizeof(mac)),
                                    fl::span<char>(out_hex));
    scrubMem(mac, sizeof(mac));
    return ok;
}

bool verifyChallengeProof(fl::span<const u8, kFleetKeyBytes> key,
                          const char* device_name,
                          const char* client_str,
                          const char* proof_hex) FL_NO_EXCEPT {
    if (!proof_hex || fl::strlen(proof_hex) != kFleetKeyHexLen) return false;
    u8 provided[kFleetKeyBytes];
    if (!hexToBytes(proof_hex, fl::span<u8>(provided, sizeof(provided)))) {
        return false;
    }
    char expected_hex[kFleetKeyHexLen + 1u] = {};
    if (!computeChallengeProof(key, device_name, client_str,
                               fl::span<char, kFleetKeyHexLen + 1u>(expected_hex))) {
        scrubMem(provided, sizeof(provided));
        return false;
    }
    u8 expected[kFleetKeyBytes];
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
                          fl::span<char, kFleetKeyHexLen + 1u> out_hex) FL_NO_EXCEPT {
    out_hex[0] = '\0';
    if (!nonce || nonce[0] == '\0' || !ssid || ssid[0] == '\0') {
        return false;
    }
    HmacSha256State ctx;
    ctx.init(fl::span<const u8>(key));
    ctx.updateStr("fastled-wifi-v1:");
    ctx.updateStr(from_peer ? from_peer : "");
    ctx.updateStr(":");
    ctx.updateStr(nonce);
    ctx.updateStr(":");
    ctx.updateStr(ssid);
    ctx.updateStr(":");
    ctx.updateStr(pass ? pass : "");
    u8 mac[kFleetKeyBytes];
    ctx.finish(fl::span<u8, kFleetKeyBytes>(mac));
    const bool ok = bytesToLowerHex(fl::span<const u8>(mac, sizeof(mac)),
                                    fl::span<char>(out_hex));
    scrubMem(mac, sizeof(mac));
    return ok;
}

bool verifyPeerWifiProof(fl::span<const u8, kFleetKeyBytes> key,
                         const char* from_peer,
                         const char* nonce,
                         const char* ssid,
                         const char* pass,
                         const char* proof_hex) FL_NO_EXCEPT {
    if (!proof_hex || fl::strlen(proof_hex) != kFleetKeyHexLen) return false;
    u8 provided[kFleetKeyBytes];
    if (!hexToBytes(proof_hex, fl::span<u8>(provided, sizeof(provided)))) {
        return false;
    }
    char expected_hex[kFleetKeyHexLen + 1u] = {};
    if (!computePeerWifiProof(key, from_peer, nonce, ssid, pass,
                              fl::span<char, kFleetKeyHexLen + 1u>(expected_hex))) {
        scrubMem(provided, sizeof(provided));
        return false;
    }
    u8 expected[kFleetKeyBytes];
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
    w.appendJsonString(has_proof ? "hmac-sha256" : "none");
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
                out.mHasAuth = (fl::strcmp(mode, "hmac-sha256") == 0);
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
    w.appendStr(",\"rssi\":");
    w.appendI32(snap.mRssi);
    w.appendStr(",\"saved\":");
    w.appendU32(snap.mSavedNetworkCount);
    w.appendStr(",\"peers\":");
    w.appendU32(snap.mPeerCount);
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
        if (w.len() + 96u >= cap) break;
        if (!first_p) w.appendChar(',');
        first_p = false;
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
        w.appendChar('}');
    }
    w.appendStr("]}");
    return w.len();
}

size_t formatPeersJson(const PeerTable& peers, char* out, size_t cap) FL_NO_EXCEPT {
    StrWriter w(out, cap);
    w.appendStr("{\"peers\":[");
    const PeerInfo* pdata = peers.data();
    for (size_t i = 0u; i < peers.count(); ++i) {
        if (w.len() + 96u >= cap) break;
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
        w.appendChar('}');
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

const char* portalHtml() FL_NO_EXCEPT {
    return portalHtmlSpan().data();
}

size_t portalHtmlLen() FL_NO_EXCEPT {
    return portalHtmlSpan().size();
}

}  // namespace wifi_portal
}  // namespace net
}  // namespace fl
