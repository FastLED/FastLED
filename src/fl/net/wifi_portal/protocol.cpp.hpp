// IWYU pragma: private

/// @file fl/net/wifi_portal/protocol.cpp.hpp
/// @brief Pure C++ protocol, DNS captive-portal responder, HTTP parser,
///        JSON codec, CRC32 multi-Wi-Fi CredentialTable, literature-backed
///        RoamController (EWMA + dwell + 3GPP Event A3 hysteresis/TTT +
///        sliding-window anti-flap), fleet PeerTable, CredentialTxn, and
///        embedded HTML UI for fl::net::WifiPortal.

#include "fl/net/wifi_portal/crypto.h"
#include "fl/stl/stdio.h"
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
constexpr u8 kCredFlagHopLimited = 8u;
// The high four bits hold the hops left plus one. 0 is a record without a count:
// the owner's own entry, or one saved before counts were kept.
constexpr u8 kCredHopsShift = 4u;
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

    // End a list row. Drops it unless it is whole and `tail` more characters fit.
    bool closeRow(size_t row_start, size_t tail) FL_NO_EXCEPT {
        if (appendChar('}') && mLen + tail < mCap) return true;
        rewind(row_start);
        return false;
    }

    // Returns the length, or 0 and an empty string if the text did not fit.
    size_t finish(const char* tail) FL_NO_EXCEPT {
        if (!appendStr(tail)) rewind(0u);
        return mLen;
    }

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
        if (ch == '{') {
            ++mPos;
            if (consume('}')) return true;
            while (true) {
                bool trunc = false;
                if (!readString(nullptr, 0u, trunc) || !consume(':') ||
                    !skipValue(depth + 1)) {
                    return false;
                }
                if (consume('}')) return true;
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
               mData[mPos] != ',' && mData[mPos] != '}' && mData[mPos] != ']') {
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
        "$('dev').textContent='FastLED \\u00b7 '+(d.device||'Device');"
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
        "const left=document.createElement('div');left.textContent=String(n.ssid||'')+(n.last_good?' \\u2605':'');"
        "const sub=document.createElement('div');sub.className='dim';sub.textContent='Priority '+n.priority+(n.backed_off?' \\u00b7 backoff':'');"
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
        "b.innerHTML='<span>'+esc(n.ssid)+'</span><span class=dim>'+(n.open?'Open':'WPA')+' \\u00b7 '+n.rssi+' dBm</span>';"
        "b.onclick=()=>{$('ssid').value=n.ssid;$('pass').focus();};box.appendChild(b);});"
        "const pb=$('peers');const sibs=d.siblings||[];"
        "pb.innerHTML=sibs.length?sibs.map(s=>'<div class=net><span>'+esc(s.name)+'</span><span class=dim>'+(s.needs_wifi?'Needs Wi-Fi':'Online '+esc(s.ip||''))+' \\u00b7 '+s.rssi+' dBm</span></div>').join(''):'No other FastLED devices detected nearby.';"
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
    mInDriver = false;
}

TxnAction CredentialTxn::onDriverConfig(bool accepted) FL_NO_EXCEPT {
    if (!mActive) return TxnAction::NONE;
    mInDriver = accepted;
    return accepted ? TxnAction::NONE : TxnAction::ROLLBACK_REFUSED;
}

void CredentialTxn::cancel() FL_NO_EXCEPT {
    scrubMem(mPending.mPass, sizeof(mPending.mPass));
    mPending = Credentials{};
    mActive = false;
    mInDriver = false;
}

TxnAction CredentialTxn::onWifiConnected(const char* connected_ssid, CredentialTable& table,
                                         Credentials& committed) FL_NO_EXCEPT {
    if (!mActive || !mInDriver || !connected_ssid || connected_ssid[0] == '\0') {
        return TxnAction::NONE;
    }
    if (fl::strcmp(connected_ssid, mPending.mSsid) != 0) return TxnAction::NONE;
    if (!table.commit(mPending)) return TxnAction::ROLLBACK_NO_ROOM;
    committed = mPending;
    cancel();
    return TxnAction::COMMIT;
}

bool ForgetPlan::any() const FL_NO_EXCEPT {
    return mHome || mRollback || mFlash || mQueued || mTest || mSharing;
}

ForgetPlan planForget(const char* ssid, const NetworkCopies& copies) FL_NO_EXCEPT {
    ForgetPlan plan;
    if (!ssid || !ssid[0]) return plan;
    const auto holds = [ssid](const char* copy) { return fl::strcmp(copy, ssid) == 0; };
    plan.mHome = holds(copies.mHome);
    plan.mRollback = holds(copies.mRollback);
    plan.mFlash = holds(copies.mFlash) || holds(copies.mStation);
    plan.mQueued = holds(copies.mQueued);
    plan.mTest = holds(copies.mTesting);
    plan.mSharing = holds(copies.mSharing);
    return plan;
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

bool CredentialTable::canStorePeer(const char* ssid) const FL_NO_EXCEPT {
    if (!ssid || !ssid[0]) return false;
    if (const auto* saved = find(ssid)) return !saved->mNoShare;
    if (mCount < kMaxSavedNetworks) return true;
    for (size_t i = 0; i < mCount; ++i) {
        if (!mEntries[i].mPinned && !mEntries[i].mNoShare) return true;
    }
    return false;
}

bool CredentialTable::upsert(const char* ssid, const char* pass, u8 priority,
                             bool mark_last_good, bool from_peer) FL_NO_EXCEPT {
    if (from_peer && !canStorePeer(ssid)) return false;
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
            if (from_peer && mEntries[i].mNoShare) continue;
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
                if (from_peer && mEntries[i].mNoShare) continue;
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

bool CredentialTable::commit(const Credentials& creds) FL_NO_EXCEPT {
    const bool from_peer = creds.mFromPeer[0] != '\0';
    if (!upsert(creds.mSsid, creds.mPass, creds.mPriority, true, from_peer)) return false;
    if (creds.mIsRoamSwitch) return true;
    for (size_t i = 0u; i < mCount; ++i) {
        NetworkRecord& rec = mEntries[i];
        if (fl::strcmp(rec.mSsid, creds.mSsid) != 0) continue;
        rec.mHopsLeft = from_peer ? clampShareHops(creds.mHopsLeft) : kHopsNotLimited;
        if (creds.mShareChoiceMade && !from_peer) rec.mNoShare = !creds.mShareWithPeers;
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

u8 clampShareHops(u8 hops) FL_NO_EXCEPT { return hops < kMaxShareHops ? hops : kMaxShareHops; }

bool mayShareCredentials(const Options& opts, bool has_fleet_key) FL_NO_EXCEPT {
    return opts.enable_peer_sharing && has_fleet_key;
}

bool mayShareNetwork(const Options& opts, bool has_fleet_key,
                     const CredentialTable& table, const char* ssid) FL_NO_EXCEPT {
    const NetworkRecord* rec = table.find(ssid);
    return rec && !rec->mNoShare && shareHops(opts, table, ssid) > 0u &&
           mayShareCredentials(opts, has_fleet_key);
}

u8 shareHops(const Options& opts, const CredentialTable& table, const char* ssid) FL_NO_EXCEPT {
    const NetworkRecord* rec = table.find(ssid);
    if (!rec) return 0u;
    const u8 most = clampShareHops(opts.max_share_hops);
    return rec->mHopsLeft < most ? rec->mHopsLeft : most;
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

const NetworkRecord* CredentialTable::best() const FL_NO_EXCEPT {
    const NetworkRecord* found = nullptr;
    for (size_t i = 0u; i < mCount; ++i) {
        if (mEntries[i].mLastGood) return &mEntries[i];
        if (!found || mEntries[i].mPriority > found->mPriority) found = &mEntries[i];
    }
    return found;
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
        const u8 hops = mEntries[i].mHopsLeft;
        if (hops == 0u) flags |= kCredFlagHopLimited;  // Firmware without counts reads this
        if (hops != kHopsNotLimited) {
            flags |= static_cast<u8>((clampShareHops(hops) + 1u) << kCredHopsShift);
        }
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
            const u8 count = static_cast<u8>(flags >> kCredHopsShift);
            u8 hops = count ? clampShareHops(static_cast<u8>(count - 1u)) : kHopsNotLimited;
            if ((flags & kCredFlagHopLimited) != 0u) hops = 0u;
            for (size_t k = 0u; k < mCount; ++k) {
                if (fl::strcmp(mEntries[k].mSsid, ssid) == 0) mEntries[k].mHopsLeft = hops;
            }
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

void PeerTable::upsertOnlinePeer(const char* name, const char* ip, i8 rssi, u32 now_ms,
                                 bool verified) FL_NO_EXCEPT {
    if (!name || name[0] == '\0') return;
    const auto kept = [&](const PeerInfo& p) {
        return !verified && p.mNeedsWifi &&
               static_cast<u32>(now_ms - p.mLastSeenMs) <= kPeerExpiryMs;
    };
    size_t idx = mCount;
    for (size_t i = 0u; i < mCount; ++i) {
        if (fl::strcmp(mPeers[i].mName, name) == 0) {
            idx = i;
            break;
        }
        if (!mPeers[i].mNeedsWifi && ip && ip[0] != '\0' &&
            fl::strcmp(mPeers[i].mIp, ip) == 0) {
            idx = i;
        }
    }
    if (idx < mCount && kept(mPeers[idx])) {
        // mLastSeenMs stays, so beacons cannot keep the sighting alive either.
        copyStr(mPeers[idx].mIp, sizeof(mPeers[idx].mIp), ip);
        return;
    }
    if (idx >= kMaxPeers) {
        u32 oldest_age = 0u;
        for (size_t i = 0u; i < mCount; ++i) {
            const u32 age = static_cast<u32>(now_ms - mPeers[i].mLastSeenMs);
            if (!kept(mPeers[i]) && age >= oldest_age) {
                oldest_age = age;
                idx = i;
            }
        }
        if (idx >= kMaxPeers) return;
    } else if (idx == mCount) {
        mPeers[idx] = PeerInfo{};
        ++mCount;
    }
    PeerInfo& p = mPeers[idx];
    if (fl::strcmp(p.mName, name) != 0) p = PeerInfo{};  // Another peer took this entry
    copyStr(p.mName, sizeof(p.mName), name);
    p.mApSsid[0] = '\0';
    copyStr(p.mIp, sizeof(p.mIp), ip);
    if (!verified) p.mRssi = rssi;  // Only beacons report one
    p.mNeedsWifi = false;
    p.mLastSeenMs = now_ms;
}

void PeerTable::upsertSetupPeer(const char* name, const char* ap_ssid, i8 rssi, u32 now_ms,
                                bool secured) FL_NO_EXCEPT {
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
    if (!secured && p.mSecured && now_ms - p.mLastSeenMs <= kPeerExpiryMs) return;
    if (fl::strcmp(p.mName, name) != 0) p = PeerInfo{};
    p.mSecured = secured;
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
    constexpr size_t kSuffix = 5u;  // "-" and four hex digits
    const size_t max_len = (cap - 1u) < 18u ? (cap - 1u) : 18u;
    size_t total = 0u;  // Cleaned characters, stored or not
    size_t keep = 0u;   // The same, without trailing separators
    char prev = '-';
    u32 hash = 2166136261u;
    u32 keep_hash = hash;
    for (const char* p = raw_name; p && *p != '\0'; ++p) {
        char c = *p;
        const bool alnum = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                           (c >= '0' && c <= '9');
        if (c == ' ') {
            if (prev == '-') continue;
            c = '-';
        } else if (!alnum && c != '-' && c != '_') {
            continue;
        }
        if (total < max_len) out[total] = c;
        ++total;
        prev = c;
        hash = (hash ^ static_cast<u8>(c)) * 16777619u;
        if (alnum) {
            keep = total;
            keep_hash = hash;
        }
    }
    if (keep == 0u) {
        copyStr(out, cap, "Node");
        return;
    }
    if (keep > max_len) {
        keep = max_len;
        if (max_len > kSuffix) {
            keep -= kSuffix;
            while (keep > 0u && (out[keep - 1u] == '-' || out[keep - 1u] == '_')) --keep;
            const u16 fold = static_cast<u16>(keep_hash ^ (keep_hash >> 16));
            const u8 bytes[2] = {static_cast<u8>(fold >> 8), static_cast<u8>(fold)};
            out[keep++] = '-';
            bytesToLowerHex(bytes, fl::span<char>(out + keep, cap - keep));
            return;
        }
    }
    out[keep] = '\0';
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

namespace {
fl::span<const char> headerValue(const char* v, size_t len) FL_NO_EXCEPT {
    while (len > 0u && (v[0] == ' ' || v[0] == '\t')) ++v, --len;
    while (len > 0u && (v[len - 1u] == ' ' || v[len - 1u] == '\t')) --len;
    return {v, len};
}

void note(HeaderCheck& check, bool good) FL_NO_EXCEPT {
    check = good && check == HeaderCheck::MISSING ? HeaderCheck::GOOD : HeaderCheck::BAD;
}

bool isOurHost(fl::span<const char> v) FL_NO_EXCEPT {
    static constexpr char kHost[] = "192.168.4.1:80";  // The port may be left out
    return (v.size() == 11u || v.size() == 14u) && fl::memcmp(v.data(), kHost, v.size()) == 0;
}

bool isJsonType(fl::span<const char> v) FL_NO_EXCEPT {
    if (v.size() > 64u || !startsWithNoCase(v.data(), v.size(), "application/json")) return false;
    return v.size() == 16u || v[16] == ';' || v[16] == ' ' || v[16] == '\t';
}
}  // namespace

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
        } else if (startsWithNoCase(buf + pos, l, "host:")) {
            note(out.mHost, isOurHost(headerValue(buf + pos + 5u, l - 5u)));
        } else if (startsWithNoCase(buf + pos, l, "origin:")) {
            const fl::span<const char> v = headerValue(buf + pos + 7u, l - 7u);
            note(out.mOrigin, v.size() > 7u && fl::memcmp(v.data(), "http://", 7u) == 0 &&
                                  isOurHost({v.data() + 7u, v.size() - 7u}));
        } else if (startsWithNoCase(buf + pos, l, "content-type:")) {
            note(out.mJson, isJsonType(headerValue(buf + pos + 13u, l - 13u)));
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

bool deriveFleetKeyFromToken(const char* token, fl::span<u8, 32> out) FL_NO_EXCEPT {
    crypto::scrub(out);
    if (!token || fl::strlen(token) < 20u) return false;
    if (!hexToBytes(token, out)) {
        crypto::sha256({static_cast<const u8*>(static_cast<const void*>(token)), fl::strlen(token)}, out);
    }
    return true;
}

namespace {
using Key32 = fl::span<const u8, 32>;
struct MeshSecret {
    u8 bytes[32] = {};
    ~MeshSecret() FL_NO_EXCEPT { crypto::scrub(bytes); }
};

// Longest transcript: two names, a client and three 128-bit hex values.
struct Fields {
    u8 data[224];
    size_t used = 0;
    bool valid = true;

    Fields& add(const char* s) FL_NO_EXCEPT {
        const size_t n = fl::strlen(s);
        if (n + 2 > sizeof(data) - used) {
            valid = false;
            return *this;
        }
        data[used++] = static_cast<u8>(n);
        data[used++] = 0;
        fl::memcpy(data + used, s, n);
        used += n;
        return *this;
    }
    MeshKey bytes() const FL_NO_EXCEPT { return {data, used}; }
};

// Single extract/expand boundary for fleet, handoff, session and traffic keys.
bool deriveMeshKey(MeshKey root, const Fields& salt, const char* label,
                   fl::span<u8, 32> out, const char* a = nullptr,
                   const char* b = nullptr) FL_NO_EXCEPT {
    Fields info;
    info.add("fl-mesh-2").add(label);
    if (a && b) info.add(a).add(b);
    return root.size() == 32 && salt.valid && info.valid &&
           crypto::hkdfSha256(root, salt.bytes(), info.bytes(), out);
}

bool meshMac(MeshKey root, const char* label, const Fields& fields,
             fl::span<char> out) FL_NO_EXCEPT {
    MeshSecret key, digest;
    if (!fields.valid || root.size() != 32) return false;
    if (label) {
        if (!deriveMeshKey(root, {}, label, key.bytes)) return false;
        root = key.bytes;
    }
    crypto::hmacSha256(root, fields.bytes(), digest.bytes);
    return bytesToLowerHex({digest.bytes, (out.size() - 1) / 2}, out);
}

bool checkMac(MeshKey key, const char* label, const Fields& fields, const char* proof) FL_NO_EXCEPT {
    char expected[33];
    return fl::strlen(proof) == 32 && meshMac(key, label, fields, expected) &&
        constantTimeEquals({static_cast<const u8*>(static_cast<const void*>(expected)), 32},
                           {static_cast<const u8*>(static_cast<const void*>(proof)), 32});
}

bool meshName(const char* name) FL_NO_EXCEPT {
    char clean[25];
    sanitizeDeviceName(name, clean, sizeof(clean));
    return name && fl::strcmp(name, clean) == 0;
}

bool meshHex(const char* s, size_t max_len = 32) FL_NO_EXCEPT {
    if (!s) return false;
    size_t n = 0;
    for (; s[n]; ++n) {
        if (n >= max_len || !((s[n] >= '0' && s[n] <= '9') ||
                              (s[n] >= 'a' && s[n] <= 'f'))) return false;
    }
    return n >= 32 && n % 2 == 0;
}

// Mesh envelopes contain only ASCII identifiers, hex and unsigned integers.
// Reject escaped aliases, duplicate fields, truncation and trailing garbage.
struct MeshField {
    const char* name;
    fl::span<char> value;
    u32* number;
};
bool readEnvelope(fl::span<const u8> body, fl::span<MeshField> fields, u32& seen) FL_NO_EXCEPT {
    seen = 0;
    for (u8 ch : body) if (ch == '\\' || ch == 0) return false;
    JsonScanner sc(static_cast<const char*>(static_cast<const void*>(body.data())), body.size());
    if (!sc.consume('{')) return false;
    do {
        char name[16];
        bool trunc = false;
        if (!sc.readString(name, sizeof(name), trunc) || trunc || !sc.consume(':')) return false;
        size_t i = 0;
        for (; i < fields.size(); ++i) if (!fl::strcmp(name, fields[i].name)) break;
        if (i == fields.size() || (seen & (1u << i))) return false;
        seen |= 1u << i;
        MeshField& field = fields[i];
        if (field.number) {
            i64 v;
            if (!sc.readInt(v) || v < 0 || v > 0xffffffffLL) return false;
            *field.number = static_cast<u32>(v);
        } else if (!sc.readString(field.value.data(), field.value.size(), trunc) || trunc) {
            return false;
        }
    } while (sc.consume(','));
    char extra;
    return sc.consume('}') && !sc.peek(extra);
}

template <size_t N> struct MeshBox {
    u8 data[N + 16];
    ~MeshBox() FL_NO_EXCEPT { crypto::scrub(data); }

    bool crypt(Key32 key, const Fields& aad, u32 seq, size_t n, bool seal) FL_NO_EXCEPT {
        if (!aad.valid || n > N) return false;
        u8 nonce[12] = {};
        writeU32Le(nonce + 4, seq);
        fl::span<u8> text(data, n);
        if (seal) return crypto::aeadSeal(key, nonce, aad.bytes(), text, text,
                                           fl::span<u8, 16>(data + n, 16));
        return crypto::aeadOpen(key, nonce, aad.bytes(), text,
                                fl::span<const u8, 16>(data + n, 16), text);
    }
};
constexpr size_t kWifiPlain = 672; // 96 bytes escaped as \u00XX plus JSON metadata.
} // namespace

bool deriveSetupPassword(MeshKey fleet_key, fl::span<char> out) FL_NO_EXCEPT {
    if (!out.empty()) out[0] = '\0';
    MeshSecret secret;
    if (out.size() <= kSetupPasswordLen ||
        !deriveMeshKey(fleet_key, {}, "setup-ap", secret.bytes)) return false;
    // No i, l, o or u: people read this aloud and type it on a phone.
    static constexpr char kAlphabet[] = "0123456789abcdefghjkmnpqrstvwxyz";
    size_t w = 0;
    for (size_t i = 0; i < 16; ++i) {
        if (i > 0 && i % 4 == 0) out[w++] = '-';
        const size_t bit = i * 5;
        const u32 pair = (static_cast<u32>(secret.bytes[bit / 8]) << 8) | secret.bytes[bit / 8 + 1];
        out[w++] = kAlphabet[(pair >> (11 - bit % 8)) & 31];
    }
    out[w] = '\0';
    return true;
}

ApSettings::~ApSettings() FL_NO_EXCEPT { scrubMem(mPassword, sizeof(mPassword)); }
PeerJoin::~PeerJoin() FL_NO_EXCEPT { scrubMem(mPassword, sizeof(mPassword)); }

bool SetupApControl::choose(ApPurpose purpose, MeshKey key, MeshRandom random,
                            ApSettings& out) FL_NO_EXCEPT {
    scrubMem(out.mPassword, sizeof(out.mPassword));
    out.mSecured = purpose == ApPurpose::BULLETIN || !key.empty();
    if (purpose == ApPurpose::BULLETIN) {
        // Used for this one broadcast and never shown, so nobody can join.
        if (random && random(fl::span<char, 33>(out.mPassword))) return true;
        scrubMem(out.mPassword, sizeof(out.mPassword));
        return false;
    }
    if (!out.mSecured && mUnknown) return false;
    if (out.mSecured && !deriveSetupPassword(key, out.mPassword)) return false;
    mRunning = mKeys;
    return true;
}

void SetupApControl::onKey(MeshKey before, MeshKey after) FL_NO_EXCEPT {
    mUnknown = false;
    if (!constantTimeEquals(before, after)) ++mKeys;
}

void SetupApControl::onKeyUnreadable(MeshKey held) FL_NO_EXCEPT {
    if (!mUnknown && held.empty()) ++mKeys;
    mUnknown = true;
}

void FleetKeyLoad::onExplicit() FL_NO_EXCEPT {
    mStarted = mExplicit = true;
    mUnreadable = false;
}

bool FleetKeyLoad::due(u32 generation, u32 now_ms) const FL_NO_EXCEPT {
    if (!mStarted) return true;
    if (mExplicit) return false;
    return generation != mGeneration ||
           (mUnreadable && static_cast<u32>(now_ms - mReadMs) >= kKeyRetryMs);
}

bool FleetKeyLoad::onRead(StoredKey result, bool explicit_key, u32 generation,
                          u32 now_ms) FL_NO_EXCEPT {
    mStarted = true;
    mGeneration = generation;
    mReadMs = now_ms;
    mUnreadable = result == StoredKey::UNREADABLE;
    mExplicit = explicit_key && result == StoredKey::FOUND;
    return !mUnreadable;
}

PortalSocketAction judgePortalSockets(int bound, int ap, u32 unbound_ms) FL_NO_EXCEPT {
    if (bound > 0 && bound == ap) return PortalSocketAction::KEEP;
    if (bound > 0) return ap > 0 ? PortalSocketAction::OPEN : PortalSocketAction::CLOSE;
    if (ap > 0) return PortalSocketAction::OPEN;
    return unbound_ms < kPortalSocketWaitMs ? PortalSocketAction::WAIT : PortalSocketAction::GIVE_UP;
}

bool preparePeerJoin(MeshKey key, const PeerInfo& peer, PeerJoin& out) FL_NO_EXCEPT {
    scrubMem(out.mPassword, sizeof(out.mPassword));
    copyStr(out.mSsid, sizeof(out.mSsid), peer.mApSsid);
    return peer.mSecured && deriveSetupPassword(key, out.mPassword);
}

size_t WifiChallenge::issue(MeshKey key, const char* name, const char* client,
                            const char* nonce, u32 now, fl::span<char> out) FL_NO_EXCEPT {
    *this = {};
    char proof[33];
    if (!meshName(name) || !meshHex(client, 64) || !meshHex(nonce) ||
        !meshMac(key, "challenge", Fields().add(name).add(client).add(nonce), proof)) return 0;
    const int n = fl::snprintf(out.data(), out.size(),
        "{\"name\":\"%s\",\"client\":\"%s\",\"nonce\":\"%s\",\"auth\":\"fl-mesh-2\",\"proof\":\"%s\"}",
        name, client, nonce, proof);
    if (n <= 0 || static_cast<size_t>(n) >= out.size() || out[n-1] != '}') return 0;
    copyStr(mName, sizeof(mName), name);
    copyStr(mClient, sizeof(mClient), client);
    copyStr(mNonce, sizeof(mNonce), nonce);
    mIssued = now;
    return n;
}

bool WifiChallenge::verify(MeshKey key, const char* expected, const char* client,
                           fl::span<const u8> reply) FL_NO_EXCEPT {
    *this = {};
    char auth[10], proof[33];
    MeshField fields[] = {{"name",mName,nullptr},{"client",mClient,nullptr},
        {"nonce",mNonce,nullptr},{"auth",auth,nullptr},{"proof",proof,nullptr}};
    u32 seen;
    mVerified = readEnvelope(reply, fields, seen) && seen == 31 &&
        !fl::strcmp(auth,"fl-mesh-2") && meshName(expected) && !fl::strcmp(expected,mName) &&
        meshHex(client,64) && !fl::strcmp(client,mClient) && meshHex(mNonce) &&
        checkMac(key,"challenge",Fields().add(mName).add(mClient).add(mNonce),proof);
    if (!mVerified) *this = {};
    return mVerified;
}

namespace {
bool wifiCrypt(MeshKey key, const WifiChallenge& c, const char* from,
               MeshBox<kWifiPlain>& box, bool seal) FL_NO_EXCEPT {
    MeshSecret secret;
    Fields aad;
    aad.add("wifi").add(from).add(c.mName).add(c.mClient).add(c.mNonce);
    return meshName(from) && deriveMeshKey(key, Fields().add(c.mClient).add(c.mNonce),
        "wifi",secret.bytes,from,c.mName) && box.crypt(secret.bytes,aad,0,kWifiPlain,seal);
}
}

size_t WifiChallenge::seal(MeshKey key, const char* from, const Credentials& creds,
                           u8 hops, fl::span<char> out) FL_NO_EXCEPT {
    const WifiChallenge c = *this;
    *this = {};
    if (!c.mVerified || hops > 8 || !meshName(from)) return 0;
    MeshBox<kWifiPlain> box;
    StrWriter w(static_cast<char*>(static_cast<void*>(box.data)), kWifiPlain);
    if (!w.appendStr("{\"ssid\":") || !w.appendJsonString(creds.mSsid) ||
        !w.appendStr(",\"pass\":") || !w.appendJsonString(creds.mPass) ||
        !w.appendStr(",\"gen\":") || !w.appendU32(creds.mGeneration) ||
        !w.appendStr(",\"priority\":") || !w.appendU32(creds.mPriority) ||
        !w.appendStr(",\"hops\":") || !w.appendU32(hops) || !w.appendChar('}')) return 0;
    fl::memset(box.data + w.len(), ' ', kWifiPlain - w.len());
    if (!wifiCrypt(key,c,from,box,true)) return 0;
    const int n = fl::snprintf(out.data(),out.size(),
        "{\"v\":2,\"from\":\"%s\",\"client\":\"%s\",\"nonce\":\"%s\",\"box\":\"",
        from,c.mClient,c.mNonce);
    if (n <= 0 || static_cast<size_t>(n) + 2 * sizeof(box.data) + 3 > out.size()) return 0;
    bytesToLowerHex(box.data, {out.data()+n,out.size()-n});
    const size_t end = n + 2 * sizeof(box.data);
    fl::memcpy(out.data()+end,"\"}",3);
    return end+2;
}

HttpVerdict judgeHttpRequest(const HttpRequest& req) FL_NO_EXCEPT {
    if (fl::strcmp(req.mPath, "/api/peer-challenge") == 0 ||
        fl::strcmp(req.mPath, "/api/peer-wifi") == 0) return HttpVerdict::HANDLE;
    const bool ours = req.mHost == HeaderCheck::GOOD;
    if (fl::strcmp(req.mMethod, "GET") == 0 || fl::strcmp(req.mMethod, "HEAD") == 0) {
        return ours ? HttpVerdict::HANDLE : HttpVerdict::REDIRECT;
    }
    const bool may_change = fl::strcmp(req.mMethod, "POST") == 0 && ours &&
                            req.mOrigin != HeaderCheck::BAD && req.mJson == HeaderCheck::GOOD;
    return may_change ? HttpVerdict::HANDLE : HttpVerdict::REFUSE;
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
    if (!sc.consume('{')) {
        copyStr(err_buf, err_cap, "invalid json");
        return false;
    }
    bool saw_ssid = false;
    bool trunc = false;
    if (!sc.consume('}')) {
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
            if (sc.consume('}')) break;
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
    if (!sc.consume('{')) {
        copyStr(err_buf, err_cap, "invalid json");
        return false;
    }
    bool saw = false;
    bool trunc = false;
    if (!sc.consume('}')) {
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
            if (sc.consume('}')) break;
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

size_t WifiChallengeSet::issue(MeshKey key, const char* name, const char* client,
                               const char* nonce, u32 now, fl::span<char> out) FL_NO_EXCEPT {
    WifiChallenge fresh;
    const size_t n = fresh.issue(key, name, client, nonce, now, out);
    if (!n) return 0;
    WifiChallenge* slot = &mSlots[0];
    for (auto& c : mSlots) {
        if (slot->mNonce[0] && (!c.mNonce[0] || now - c.mIssued > now - slot->mIssued)) slot = &c;
    }
    *slot = fresh;
    return n;
}

void WifiChallengeSet::clear() FL_NO_EXCEPT {
    for (auto& c : mSlots) c = {};
}

namespace {
// Kept out of line: the hex copy must leave the stack before the key
// derivation starts, or a handoff nearly fills an 8 KB loop task.
FL_NO_INLINE bool readHandoff(fl::span<const u8> body, MeshBox<kWifiPlain>& box, fl::span<char, 25> from,
                              fl::span<char, 65> client, fl::span<char, 33> nonce) FL_NO_EXCEPT {
    char hex[2 * (kWifiPlain + 16) + 1];
    u32 version, seen;
    MeshField fields[] = {{"v",{},&version},{"from",from,nullptr},{"client",client,nullptr},
                          {"nonce",nonce,nullptr},{"box",hex,nullptr}};
    return readEnvelope(body,fields,seen) && seen == 31 && version == 2 && hexToBytes(hex,box.data);
}
}

bool WifiChallengeSet::open(MeshKey key, fl::span<const u8> body, u32 now,
                            const CredentialTable& table, Credentials& creds) FL_NO_EXCEPT {
    scrubMem(&creds, sizeof(creds));
    char from[25], client[65], nonce[33];
    MeshBox<kWifiPlain> box;
    if (key.size() != 32 || !readHandoff(body,box,from,client,nonce)) return false;
    WifiChallenge c;
    for (auto& slot : mSlots) {
        if (!slot.mNonce[0] || fl::strcmp(client,slot.mClient) || fl::strcmp(nonce,slot.mNonce)) continue;
        c = slot;
        slot = {};
        break;
    }
    if (!c.mNonce[0] || now - c.mIssued > kChallengeNonceTtlMs || !wifiCrypt(key,c,from,box,false)) return false;

    JsonScanner sc(static_cast<const char*>(static_cast<const void*>(box.data)), kWifiPlain);
    Credentials parsed;
    bool trunc = false;
    auto field = [&](const char* expected) FL_NO_EXCEPT {
        char name[12];
        return sc.readString(name,sizeof(name),trunc) && !trunc &&
               !fl::strcmp(name,expected) && sc.consume(':');
    };
    i64 gen, priority, hops;
    char extra;
    const bool valid = sc.consume('{') && field("ssid") &&
        sc.readString(parsed.mSsid,sizeof(parsed.mSsid),trunc) && !trunc && parsed.mSsid[0] &&
        sc.consume(',') && field("pass") && sc.readString(parsed.mPass,sizeof(parsed.mPass),trunc) &&
        !trunc && sc.consume(',') && field("gen") && sc.readInt(gen) && gen >= 0 && gen <= 0xffffffffLL &&
        sc.consume(',') && field("priority") && sc.readInt(priority) && priority >= 0 && priority <= 255 &&
        sc.consume(',') && field("hops") && sc.readInt(hops) && hops >= 0 && hops <= 8 &&
        sc.consume('}') && !sc.peek(extra);
    const bool accept = valid && table.canStorePeer(parsed.mSsid);
    if (accept) {
        copyStr(parsed.mFromPeer,sizeof(parsed.mFromPeer),from);
        parsed.mGeneration = static_cast<u32>(gen);
        parsed.mPriority = static_cast<u8>(priority);
        parsed.mHopsLeft = static_cast<u8>(hops);
        parsed.mShareWithPeers = hops > 0;
        creds = parsed;
    }
    scrubMem(&parsed,sizeof(parsed));
    return accept;
}

HandoffAction judgeHandoff(const Credentials* pending, const Credentials& incoming) FL_NO_EXCEPT {
    if (!pending || pending->mIsRoamSwitch) return HandoffAction::APPLY;
    return fl::strcmp(pending->mSsid, incoming.mSsid) || fl::strcmp(pending->mPass, incoming.mPass)
               ? HandoffAction::BUSY : HandoffAction::DUPLICATE;
}

HealOutcome handoffOutcome(const char* http_reply) FL_NO_EXCEPT {
    if (!http_reply || (fl::strncmp(http_reply, "HTTP/1.1 ", 9u) != 0 &&
                        fl::strncmp(http_reply, "HTTP/1.0 ", 9u) != 0)) return HealOutcome::FAILED;
    if (fl::strncmp(http_reply + 9, "200", 3u) == 0) return HealOutcome::DELIVERED;
    return fl::strncmp(http_reply + 9, "409", 3u) == 0 ? HealOutcome::BUSY : HealOutcome::FAILED;
}

void enqueueBulletin(fl::span<BulletinMessage> queue, size_t& count,
                     const BulletinMessage& msg) FL_NO_EXCEPT {
    if (count < queue.size()) {
        queue[count++] = msg;
    } else if (msg.mAuthenticated) {
        for (auto& entry : queue) {
            if (!entry.mAuthenticated && entry.mOp == BulletinOp::SOS_NEED_CREDS) {
                entry = msg;
                return;
            }
        }
    }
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
    return w.finish("}");
}

size_t formatScanJson(bool scanning, fl::span<const ScanEntry> nets,
                      const PeerTable& peers, char* out, size_t cap) FL_NO_EXCEPT {
    StrWriter w(out, cap);
    w.appendStr("{\"scanning\":");
    w.appendStr(scanning ? "true" : "false");
    w.appendStr(",\"nets\":[");
    static constexpr char kSiblings[] = "],\"siblings\":[";
    bool first = true;
    for (size_t i = 0u; i < nets.size() && i < kMaxScanEntries; ++i) {
        if (nets[i].mSsid[0] == '\0') continue;
        const size_t row_start = w.len();
        if (!first) w.appendChar(',');
        w.appendStr("{\"ssid\":");
        w.appendJsonString(nets[i].mSsid);
        w.appendStr(",\"rssi\":");
        w.appendI32(nets[i].mRssi);
        w.appendStr(",\"ch\":");
        w.appendU32(nets[i].mChannel);
        w.appendStr(",\"open\":");
        w.appendStr(nets[i].mOpen ? "true" : "false");
        if (!w.closeRow(row_start, sizeof(kSiblings) + 1u)) break;
        first = false;
    }
    w.appendStr(kSiblings);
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
        if (!w.closeRow(row_start, 2u)) break;
        first_p = false;
    }
    return w.finish("]}");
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
        if (!w.closeRow(row_start, 2u)) break;
    }
    return w.finish("]}");
}

size_t formatSavedNetworksJson(const CredentialTable& table, u32 now_ms,
                               char* out, size_t cap) FL_NO_EXCEPT {
    StrWriter w(out, cap);
    w.appendStr("{\"networks\":[");
    const NetworkRecord* data = table.data();
    for (size_t i = 0u; i < table.count(); ++i) {
        const size_t row_start = w.len();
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
        if (!w.closeRow(row_start, 2u)) break;
    }
    return w.finish("]}");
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
    if (!sc.consume('{')) return false;
    bool valid_type = false;
    bool trunc = false;
    if (!sc.consume('}')) {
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
            if (sc.consume('}')) break;
            if (!sc.consume(',')) return false;
        }
    }
    return valid_type && out.mName[0] != '\0';
}

// ---------------------------------------------------------------------------
// Eight established sessions plus two independently expiring inbound handshakes.
// ---------------------------------------------------------------------------

namespace {
void installKeys(PeerSession& s, Key32 root, bool initiator) FL_NO_EXCEPT {
    deriveMeshKey(root, {}, initiator ? "i2r" : "r2i", s.mSend);
    deriveMeshKey(root, {}, initiator ? "r2i" : "i2r", s.mReceive);
    if (!initiator) deriveMeshKey(root, {}, "ack", s.mAck);
}
}

PeerSessionTable::~PeerSessionTable() FL_NO_EXCEPT { clear(); }

void PeerSessionTable::clear() FL_NO_EXCEPT {
    scrubMem(mSlots,sizeof(mSlots));
    scrubMem(mOutbound,sizeof(mOutbound));
    scrubMem(mSeen,sizeof(mSeen));
}

bool PeerSessionTable::upsertPending(const char* peer_name, const char* ip,
                                     Key32 root, const char* nonce, u32 now) FL_NO_EXCEPT {
    if (!meshName(peer_name)) return false;
    pruneExpired(now);
    if (countEstablished() == kMaxPeerSessions && !findEstablished(peer_name)) return false;
    PeerSession* slot = nullptr;
    for (size_t i = kMaxPeerSessions; i < kSlots; ++i) {
        auto& s = mSlots[i];
        if (s.mState == PeerSessionState::EMPTY) {
            slot = &s;
            break;
        }
        const u32 age = now - s.mLastActiveMs;
        if (age >= kPendingHoldMs && (!slot || age > now - slot->mLastActiveMs)) slot = &s;
    }
    if (!slot) return false;
    scrubMem(slot,sizeof(*slot));
    copyStr(slot->mName,sizeof(slot->mName),peer_name);
    copyStr(slot->mIp,sizeof(slot->mIp),ip);
    copyStr(slot->mNonce,sizeof(slot->mNonce),nonce);
    installKeys(*slot,root,false);
    slot->mLastActiveMs = now;
    slot->mState = PeerSessionState::PENDING;
    return true;
}

PeerSession* PeerSessionTable::destination(const char* peer, u32 now, u32 tenure) FL_NO_EXCEPT {
    PeerSession* candidate = nullptr;
    for (size_t i = 0; i < kMaxPeerSessions; ++i) {
        auto& s = mSlots[i];
        if (s.mState == PeerSessionState::EMPTY) candidate = &s;
        else if (!fl::strcmp(s.mName,peer)) return &s;
        else if (now - s.mLastActiveMs >= tenure &&
                 (!candidate || (candidate->mState != PeerSessionState::EMPTY &&
                  now - s.mLastActiveMs > now - candidate->mLastActiveMs))) candidate = &s;
    }
    return candidate;
}

bool PeerSessionTable::upsertEstablished(const char* peer, const char* ip, Key32 root,
                                         const char* nonce, u32 now, u32 tenure) FL_NO_EXCEPT {
    if (!meshName(peer)) return false;
    pruneExpired(now);
    auto* s = destination(peer,now,tenure);
    if (!s) return false;
    dropHandshakes(peer,false);
    scrubMem(s,sizeof(*s));
    copyStr(s->mName,sizeof(s->mName),peer);
    copyStr(s->mIp,sizeof(s->mIp),ip);
    copyStr(s->mNonce,sizeof(s->mNonce),nonce);
    installKeys(*s,root,true);
    s->mLastActiveMs = s->mOpenedMs = now;
    s->mInitiator = true;
    s->mState = PeerSessionState::ESTABLISHED;
    return true;
}

bool PeerSessionTable::promote(PeerSession& pending, u32 now) FL_NO_EXCEPT {
    auto* dest = destination(pending.mName,now,kPeerSessionMinTenureMs);
    if (!dest) return false;
    scrubMem(dest,sizeof(*dest));
    crypto::scrub(pending.mAck);
    *dest = pending;
    dest->mState = PeerSessionState::ESTABLISHED;
    dest->mLastActiveMs = now;
    dropHandshakes(dest->mName,true);
    return true;
}

void PeerSessionTable::dropHandshakes(const char* peer, bool inbound) FL_NO_EXCEPT {
    for (auto& hs : mOutbound) if (!fl::strcmp(hs.peer,peer)) hs = {};
    if (!inbound) return;
    for (size_t i = kMaxPeerSessions; i < kSlots; ++i) {
        if (!fl::strcmp(mSlots[i].mName,peer)) scrubMem(&mSlots[i],sizeof(mSlots[i]));
    }
}

PeerSession* PeerSessionTable::established(const char* peer) FL_NO_EXCEPT {
    for (size_t i = 0; i < kMaxPeerSessions; ++i) {
        if (mSlots[i].mState == PeerSessionState::ESTABLISHED &&
            !fl::strcmp(mSlots[i].mName,peer)) return &mSlots[i];
    }
    return nullptr;
}

const PeerSession* PeerSessionTable::find(const char* peer) const FL_NO_EXCEPT {
    if (peer) for (const auto& s : mSlots) {
        if (s.mState != PeerSessionState::EMPTY && !fl::strcmp(s.mName,peer)) return &s;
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
            if (mSlots[i].mTxSeq >= 0xfffffffeu) return false;
            ++mSlots[i].mTxSeq;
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
    bool removed = false;
    for (auto& hs : mOutbound) if (!fl::strcmp(hs.peer,peer_name)) hs = {};
    for (size_t i = 0; i < kSlots; ++i) {
        if (mSlots[i].mState != PeerSessionState::EMPTY &&
            fl::strcmp(mSlots[i].mName, peer_name) == 0) {
            scrubMem(&mSlots[i], sizeof(mSlots[i]));
            removed = true;
        }
    }
    return removed;
}

size_t PeerSessionTable::pruneExpired(u32 now_ms, u32 pending_ttl_ms,
                                      u32 session_ttl_ms) FL_NO_EXCEPT {
    size_t pruned = 0u;
    for (auto& hs : mOutbound) if (now_ms - hs.sent > pending_ttl_ms) hs = {};
    for (size_t i = 0; i < kSlots; ++i) {
        if (mSlots[i].mState == PeerSessionState::EMPTY) continue;
        const u32 ttl = (mSlots[i].mState == PeerSessionState::PENDING)
                            ? pending_ttl_ms
                            : session_ttl_ms;
        if (static_cast<u32>(now_ms - mSlots[i].mLastActiveMs) > ttl) {
            scrubMem(&mSlots[i],sizeof(mSlots[i]));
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
    for (size_t i = 0; i < kSlots; ++i) {
        if (mSlots[i].mState == PeerSessionState::PENDING) ++n;
    }
    return n;
}

u8 PeerSessionTable::countActive() const FL_NO_EXCEPT {
    u8 n = 0u;
    for (size_t i = 0; i < kSlots; ++i) {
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
    for (size_t i = 0u; i < kMaxTrackedIps; ++i) {
        mBeaconStarts[i] = mResponses[i] = mRekeys[i] = Meter{};
    }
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

bool PeerFloodGuard::spend(fl::span<Meter> table, u32 key, u32 now_ms, u32 window_ms,
                           u8 max) FL_NO_EXCEPT {
    Meter* slot = &table[0];
    for (auto& m : table) {
        if (static_cast<u32>(now_ms - m.mStartMs) >= window_ms) m.mCount = 0u;
        if (m.mCount != 0u && m.mKey == key) {
            if (m.mCount >= max) return false;
            ++m.mCount;
            return true;
        }
        if (slot->mCount != 0u &&
            (m.mCount == 0u || now_ms - m.mStartMs > now_ms - slot->mStartMs)) slot = &m;
    }
    slot->mKey = key;
    slot->mStartMs = now_ms;
    slot->mCount = 1u;
    return true;
}

bool PeerFloodGuard::allowBeaconHandshake(const char* ip, u32 now_ms) FL_NO_EXCEPT {
    return spend(mBeaconStarts, hashSsidSmall(ip), now_ms, kHandshakeRetryMs, 1u);
}

bool PeerFloodGuard::allowResponse(const char* peer_name, u32 now_ms) FL_NO_EXCEPT {
    return spend(mResponses, hashSsidSmall(peer_name), now_ms, kFloodBurstWindowMs,
                 kMaxResponsesPerPeer);
}

bool PeerFloodGuard::allowRekeyReply(const char* peer_name, const char* ip,
                                     u32 now_ms) FL_NO_EXCEPT {
    return spend(mRekeys, hashSsidSmall(peer_name) * 31u ^ hashSsidSmall(ip), now_ms,
                 kRekeyReplyIntervalMs, 1u);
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
    for (auto& sos : mSos) sos = SignedSos{};
    mFailStreak = 0u;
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
    if (isPaused(now_ms)) return false;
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

bool PeerHealScheduler::selectPeer(const PeerTable& peers, u32 now_ms, bool share_pass,
                                   PeerInfo& out_peer) const FL_NO_EXCEPT {
    if (isPaused(now_ms)) return false;
    bool found = false;
    bool best_signed = false;
    i8 best_rssi = -128;
    const PeerInfo* data = peers.data();
    for (size_t i = 0u; i < peers.count(); ++i) {
        const PeerInfo& p = data[i];
        if (!p.mNeedsWifi || !p.mSecured || p.mApSsid[0] == '\0') continue;
        if (share_pass ? p.mShared : isOnCooldown(p.mApSsid, now_ms)) continue;
        const bool has_sos = hasSignedSos(p.mName, now_ms);
        if (!found || (has_sos != best_signed ? has_sos : p.mRssi > best_rssi)) {
            best_signed = has_sos;
            best_rssi = p.mRssi;
            out_peer = p;
            found = true;
        }
    }
    return found;
}

void PeerHealScheduler::noteSignedSos(u16 source_hash, u32 now_ms) FL_NO_EXCEPT {
    SignedSos* slot = &mSos[0];
    for (auto& sos : mSos) {
        if (sos.mHash == source_hash) {
            slot = &sos;
            break;
        }
        if (slot->mHash != 0u &&
            (sos.mHash == 0u || now_ms - sos.mSeenMs > now_ms - slot->mSeenMs)) slot = &sos;
    }
    slot->mHash = source_hash;
    slot->mSeenMs = now_ms;
}

bool PeerHealScheduler::hasSignedSos(const char* name, u32 now_ms) const FL_NO_EXCEPT {
    const u16 hash = bulletinNodeHash(name);
    for (const auto& sos : mSos) {
        if (sos.mHash == hash && now_ms - sos.mSeenMs <= kSignedSosWindowMs) return true;
    }
    return false;
}

void PeerHealScheduler::endPause() FL_NO_EXCEPT { mFailStreak = 0u; }

bool PeerHealScheduler::isPaused(u32 now_ms) const FL_NO_EXCEPT {
    if (mFailStreak < 2u) return false;
    u32 pause = kPeerHealPauseBaseMs << (mFailStreak - 2u);
    if (pause > kPeerHealPauseMaxMs) pause = kPeerHealPauseMaxMs;
    return static_cast<u32>(now_ms - mLastFailMs) < pause;
}

void PeerHealScheduler::recordAttempt(const char* ap_ssid, HealOutcome outcome, u32 now_ms,
                                      u32 base_cooldown_ms) FL_NO_EXCEPT {
    if (outcome == HealOutcome::DELIVERED) {
        mFailStreak = 0u;
    } else if (outcome == HealOutcome::FAILED) {
        if (mFailStreak < 6u) ++mFailStreak;
        mLastFailMs = now_ms;
    }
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
    if (outcome == HealOutcome::BUSY) {
        e.mDurationMs = kPeerHealBusyCooldownMs;
    } else if (outcome == HealOutcome::DELIVERED) {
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

namespace {
using Packet = PeerPacketType;
using Action = MeshAction;

size_t packetSize(int n, fl::span<char> out) FL_NO_EXCEPT {
    // fl::snprintf can return bytes stored even on truncation.
    return n > 0 && static_cast<size_t>(n) < out.size() && out[n-1] == '}'
               ? static_cast<size_t>(n) : 0;
}

bool sessionRoot(MeshKey key, const char* initiator, const char* responder,
                 const char* client, const char* nonce, const char* first, const char* second,
                 MeshSecret& root) FL_NO_EXCEPT {
    return deriveMeshKey(key,Fields().add(client).add(nonce).add(first).add(second),
                         "session",root.bytes,initiator,responder);
}

Fields messageFields(const char* from, const char* to, u32 seq) FL_NO_EXCEPT {
    char number[11];
    fl::snprintf(number,sizeof(number),"%u",static_cast<unsigned>(seq));
    Fields aad;
    aad.add("msg").add(from).add(to).add(number);
    return aad;
}

Fields controlFields(const char* from, const char* to, u32 seq) FL_NO_EXCEPT {
    char number[11];
    fl::snprintf(number,sizeof(number),"%u",static_cast<unsigned>(seq));
    Fields fields;
    fields.add(from).add(to).add(number);
    return fields;
}

// Names one sealed box. It covers the ciphertext as well as the tag: a changed
// box with a genuine tag must not pass for the one that was sent.
bool boxMark(fl::span<const u8> box, fl::span<char, 33> out) FL_NO_EXCEPT {
    u8 digest[32];
    crypto::sha256(box,digest);
    return bytesToLowerHex({digest,16},out);
}
}

bool parsePeerPacket(fl::span<const u8> body, PeerPacket& p) FL_NO_EXCEPT {
    p = {};
    BeaconMessage beacon;
    if (parseBeaconJson(body,beacon)) {
        p.mType = Packet::BEACON;
        copyStr(p.mFrom,sizeof(p.mFrom),beacon.mName);
        p.mRssi = beacon.mRssi;
        return meshName(p.mFrom);
    }
    char type[12];
    MeshField fields[] = {{"t",type,nullptr},{"from",p.mFrom,nullptr},{"to",p.mTo,nullptr},
        {"c",p.mClient,nullptr},{"n",p.mNonce,nullptr},{"k",p.mKeyHalf,nullptr},
        {"p",p.mProof,nullptr},{"seq",{},&p.mSeq},{"box",p.mBox,nullptr}};
    u32 seen;
    if (!readEnvelope(body,fields,seen) || (seen & 7) != 7 ||
        !meshName(p.mFrom) || !meshName(p.mTo)) return false;
    constexpr u32 common = 7, client = 8, nonce = 16, half = 32, proof = 64, seq = 128, box = 256;
    if (!fl::strcmp(type,"fl_chal") && seen == (common|client|half|proof)) p.mType = Packet::CHALLENGE;
    if (!fl::strcmp(type,"fl_resp") && seen == (common|client|nonce|half|proof)) p.mType = Packet::RESPONSE;
    if (!fl::strcmp(type,"fl_ack") && seen == (common|nonce|proof)) p.mType = Packet::ACK;
    if (!fl::strcmp(type,"fl_deny") && seen == (common|client|proof)) p.mType = Packet::DENY;
    if (!fl::strcmp(type,"fl_rekey") && seen == (common|seq|proof|box) &&
        fl::strlen(p.mBox) == 32) p.mType = Packet::REKEY;
    if (!fl::strcmp(type,"fl_msg") && seen == (common|seq|box)) p.mType = Packet::MESSAGE;
    return p.mType != Packet::UNKNOWN && (!(seen & client) || meshHex(p.mClient)) &&
        (!(seen & nonce) || meshHex(p.mNonce)) && (!(seen & half) || meshHex(p.mKeyHalf)) &&
        (!(seen & proof) || meshHex(p.mProof)) && (!(seen & seq) || (p.mSeq && p.mSeq < 0xffffffffu)) &&
        (!(seen & box) || meshHex(p.mBox,sizeof(p.mBox)-1));
}

size_t PeerSessionTable::start(MeshKey key, const char* me, const char* peer, const char* ip,
                               MeshStart why, u32 now, PeerFloodGuard& guard, MeshRandom random,
                               fl::span<char> out) FL_NO_EXCEPT {
    if (key.size() != 32 || !meshName(me) || !meshName(peer) || !fl::strcmp(me,peer) ||
        !ip || !random || guard.isPeerBackedOff(peer,now)) return 0;
    const bool request = why == MeshStart::REQUEST;
    Outbound* slot = nullptr;
    Outbound* free_slot = nullptr;
    Outbound* victim = nullptr;
    size_t used = 0;
    for (auto& hs : mOutbound) {
        const u32 age = now - hs.sent;
        if (!hs.peer[0] || age > kPeerSessionPendingTtlMs) {
            free_slot = &hs;
            continue;
        }
        ++used;
        const bool same_peer = !fl::strcmp(hs.peer,peer);
        if (same_peer && !fl::strcmp(hs.ip,ip)) {
            if (age < kHandshakeRetryMs) return 0;
            slot = &hs;
        }
        if (age >= kHandshakeEvictMs && (hs.why == MeshStart::BEACON || (request && same_peer)) &&
            (!victim || age > now - victim->sent)) victim = &hs;
    }
    if (!slot) slot = free_slot && (request || used + 1 < kOutboundHandshakes) ? free_slot : victim;
    if (!slot || !(request ? guard.allowGlobalHandshake(now)
                           : guard.allowBeaconHandshake(ip,now))) return 0;
    Outbound hs;
    char proof[33];
    if (!random(fl::span<char, 33>(hs.client)) || !random(fl::span<char, 33>(hs.half)) ||
        !meshMac(key,"lan-chal",Fields().add(me).add(peer).add(hs.client).add(hs.half),proof)) return 0;
    const size_t n = packetSize(fl::snprintf(out.data(),out.size(),
        "{\"t\":\"fl_chal\",\"from\":\"%s\",\"to\":\"%s\",\"c\":\"%s\",\"k\":\"%s\",\"p\":\"%s\"}",
        me,peer,hs.client,hs.half,proof),out);
    if (n) {
        copyStr(hs.peer,sizeof(hs.peer),peer);
        copyStr(hs.ip,sizeof(hs.ip),ip);
        hs.sent = now;
        hs.why = why;
        *slot = hs;
    }
    return n;
}

size_t PeerSessionTable::sealMessage(const char* me, const char* peer, const char* payload,
                                    u32 now, fl::span<char> out) FL_NO_EXCEPT {
    PeerSession* s = peer ? established(peer) : nullptr;
    if (!s || !meshName(me) || !payload) return 0;
    const size_t n = fl::strlen(payload);
    u32 seq;
    if (n > kMaxPeerMessageLen || !nextTxSeq(peer,seq,now)) return 0;
    MeshBox<kMaxPeerMessageLen> box;
    fl::memcpy(box.data,payload,n);
    if (!box.crypt(s->mSend,messageFields(me,peer,seq),seq,n,true)) return 0;
    char hex[2*(kMaxPeerMessageLen+16)+1];
    boxMark({box.data,n+16},fl::span<char, 33>(hex,33));
    hex[2*kSentMarkBytes] = 0;
    hexToBytes(hex,s->mSentMarks[seq % kSentMarks]);
    bytesToLowerHex({box.data,n+16},hex);
    return packetSize(fl::snprintf(out.data(),out.size(),
        "{\"t\":\"fl_msg\",\"from\":\"%s\",\"to\":\"%s\",\"seq\":%u,\"box\":\"%s\"}",
        me,peer,static_cast<unsigned>(seq),hex),out);
}

MeshAction PeerSessionTable::receive(MeshKey key, const char* me, const PeerPacket& p,
                                     const char* ip, u32 now, PeerFloodGuard& guard,
                                     MeshRandom random, fl::span<char> out,
                                     fl::span<char> plaintext) FL_NO_EXCEPT {
    scrubMem(plaintext.data(), plaintext.size());
    const char* peer = p.mFrom;
    if (!ip || !meshName(me) || !meshName(peer) || !fl::strcmp(peer,me)) return Action::DROP;
    PeerSession* current = established(peer);
    if (p.mType == Packet::BEACON) {
        if (!guard.allowInbound(ip,peer,now)) return Action::DROP;
        const bool wanted = current ? fl::strcmp(ip,current->mIp) != 0
            : fl::strcmp(me,peer) < 0 && countEstablished() < kMaxPeerSessions;
        return wanted && start(key,me,peer,ip,MeshStart::BEACON,now,guard,random,out)
            ? Action::CHALLENGE : Action::BEACON;
    }
    if (key.size() != 32 || fl::strcmp(p.mTo,me)) return Action::DROP;
    // From here on: cheap rejections first. Only a failed proof is counted.
    const auto failed = [&]() {
        guard.allowInbound(ip,peer,now);
        return Action::DROP;
    };
    char proof[33];
    MeshSecret root;
    if (p.mType == Packet::CHALLENGE) {
        const u32 id = hashSsidSmall(p.mClient);
        for (u32 seen : mSeen) if (seen == id) return Action::DROP;
        // The lower name has just won a crossed handshake. An answer now could make
        // each end switch to the key the other one is leaving. See RESPONSE.
        if (!random || (current && current->mInitiator && now - current->mOpenedMs < kCrossingMs &&
                        fl::strcmp(me,peer) < 0)) return Action::DROP;
        if (!checkMac(key,"lan-chal",Fields().add(peer).add(me).add(p.mClient).add(p.mKeyHalf),p.mProof))
            return failed();
        if (!guard.allowResponse(peer,now)) return Action::DROP;
        mSeen[mSeenNext] = id;
        mSeenNext = static_cast<u8>((mSeenNext + 1u) % kSeenChallenges);
        pruneExpired(now);
        if (countEstablished() == kMaxPeerSessions && !established(peer)) {
            if (!meshMac(key,"lan-deny",Fields().add(me).add(peer).add(p.mClient),proof)) return Action::DROP;
            return packetSize(fl::snprintf(out.data(),out.size(),
                "{\"t\":\"fl_deny\",\"from\":\"%s\",\"to\":\"%s\",\"c\":\"%s\",\"p\":\"%s\"}",
                me,peer,p.mClient,proof),out) ? Action::REPLY : Action::DROP;
        }
        // Our own handshake with this peer goes on. See RESPONSE for the tie.
        char nonce[33], half[33];
        if (!random(fl::span<char, 33>(nonce)) || !random(fl::span<char, 33>(half)) ||
            !sessionRoot(key,peer,me,p.mClient,nonce,p.mKeyHalf,half,root) ||
            !upsertPending(peer,ip,root.bytes,nonce,now) ||
            !meshMac(key,"lan-resp",Fields().add(me).add(peer).add(p.mClient).add(nonce)
                     .add(p.mKeyHalf).add(half),proof)) return Action::DROP;
        return packetSize(fl::snprintf(out.data(),out.size(),
            "{\"t\":\"fl_resp\",\"from\":\"%s\",\"to\":\"%s\",\"c\":\"%s\",\"n\":\"%s\",\"k\":\"%s\",\"p\":\"%s\"}",
            me,peer,p.mClient,nonce,half,proof),out) ? Action::REPLY : Action::DROP;
    }
    if (p.mType == Packet::RESPONSE || p.mType == Packet::DENY) {
        for (auto& hs : mOutbound) {
            if (fl::strcmp(hs.peer,peer) || fl::strcmp(hs.ip,ip) || fl::strcmp(hs.client,p.mClient) ||
                now-hs.sent > kPeerSessionPendingTtlMs) continue;
            Fields fields;
            fields.add(peer).add(me).add(p.mClient);
            if (p.mType == Packet::DENY) {
                if (!checkMac(key,"lan-deny",fields,p.mProof)) return failed();
                hs = {};
                guard.recordPeerBackoff(peer,now);
                return Action::DROP;
            }
            if (!checkMac(key,"lan-resp",fields.add(p.mNonce).add(hs.half).add(p.mKeyHalf),p.mProof))
                return failed();
            if (!sessionRoot(key,me,peer,p.mClient,p.mNonce,hs.half,p.mKeyHalf,root)) return Action::DROP;
            hs = {};
            MeshSecret ack;
            if (!deriveMeshKey(root.bytes,{},"ack",ack.bytes) ||
                !meshMac(ack.bytes,nullptr,Fields().add(me).add(peer).add(p.mNonce),proof) ||
                !packetSize(fl::snprintf(out.data(),out.size(),
                    "{\"t\":\"fl_ack\",\"from\":\"%s\",\"to\":\"%s\",\"n\":\"%s\",\"p\":\"%s\"}",
                    me,peer,p.mNonce,proof),out) ||
                !upsertEstablished(peer,ip,root.bytes,p.mNonce,now)) return Action::DROP;
            // Crossed handshakes, both answered: the one begun by the lower name
            // wins. The lower name now ignores the other ACK. The higher name
            // still takes one, which proves the peer chose this way.
            if (fl::strcmp(me,peer) < 0) dropHandshakes(peer,true);
            guard.clearPeerBackoff(peer);
            return Action::OPEN_REPLY;
        }
        return Action::DROP;
    }
    if (p.mType == Packet::ACK) {
        for (size_t i = kMaxPeerSessions; i < kSlots; ++i) {
            auto& s = mSlots[i];
            if (s.mState != PeerSessionState::PENDING || fl::strcmp(s.mName,peer) ||
                fl::strcmp(s.mNonce,p.mNonce) || fl::strcmp(s.mIp,ip) ||
                now - s.mLastActiveMs > kPeerSessionPendingTtlMs) continue;
            if (!checkMac(s.mAck,nullptr,Fields().add(peer).add(me).add(p.mNonce),p.mProof))
                return failed();
            if (!promote(s,now)) return Action::DROP;
            guard.clearPeerBackoff(peer);
            return Action::OPEN;
        }
        return Action::DROP;
    }
    if (!p.mSeq || p.mSeq == 0xffffffffu) return Action::DROP;
    if (p.mType == Packet::REKEY) {
        if (!current || fl::strcmp(ip,current->mIp) || current->mTxSeq - p.mSeq >= kSentMarks)
            return Action::DROP;
        u8 named[16];
        fl::span<u8> sent(current->mSentMarks[p.mSeq % kSentMarks]);
        if (!hexToBytes(p.mBox,named) || !constantTimeEquals({named,kSentMarkBytes},sent))
            return Action::DROP;
        if (!checkMac(key,"lan-rekey",controlFields(peer,me,p.mSeq).add(p.mBox),p.mProof))
            return failed();
        crypto::scrub(sent);
        return start(key,me,peer,ip,MeshStart::REQUEST,now,guard,random,out)
            ? Action::CHALLENGE : Action::DROP;
    }
    if (p.mType != Packet::MESSAGE) return Action::DROP;
    const size_t len = fl::strlen(p.mBox);
    if (len < 32 || len % 2 || len >= sizeof(p.mBox)) return Action::DROP;
    const size_t n = len/2 - 16;
    MeshBox<kMaxPeerMessageLen> box;
    if (!hexToBytes(p.mBox,{box.data,n+16})) return Action::DROP;
    // An old sequence is opened too: it may be a new session whose ACK was lost.
    if (current && box.crypt(current->mReceive,messageFields(peer,me,p.mSeq),p.mSeq,n,false)) {
        if (plaintext.size() <= n || !acceptRxSeq(peer,p.mSeq,ip,now)) return Action::DROP;
        fl::memcpy(plaintext.data(),box.data,n);
        plaintext[n] = 0;
        return Action::MESSAGE;
    }
    failed();
    if (!guard.allowRekeyReply(peer,ip,now)) return Action::DROP;
    char mark[33];
    // A failed open wiped the box.
    if (!hexToBytes(p.mBox,{box.data,n+16}) || !boxMark({box.data,n+16},mark) ||
        !meshMac(key,"lan-rekey",controlFields(me,peer,p.mSeq).add(mark),proof)) return Action::DROP;
    return packetSize(fl::snprintf(out.data(),out.size(),
        "{\"t\":\"fl_rekey\",\"from\":\"%s\",\"to\":\"%s\",\"seq\":%u,\"box\":\"%s\",\"p\":\"%s\"}",
        me,peer,static_cast<unsigned>(p.mSeq),mark,proof),out) ? Action::REPLY : Action::DROP;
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
    char operation[] = {bulletinOpToChar(op), 0};
    char sequence[5] = {}, source[5] = {}, argument[5] = {};
    writeHexU16(seq,sequence);
    writeHexU16(src_hash,source);
    writeHexU16(arg,argument);
    meshMac(fleet_key,"bulletin",Fields().add(operation).add(sequence).add(source).add(argument),out_tag);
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

void BulletinSequence::restore(u16 stored) FL_NO_EXCEPT { mLast = mReserved = stored; }

u16 BulletinSequence::reserve() FL_NO_EXCEPT {
    mReserved = static_cast<u16>(mLast + kBulletinSeqBlock);
    if (mReserved == 0u) mReserved = 1u;  // Zero means nothing stored
    return mReserved;
}

u16 BulletinSequence::next() FL_NO_EXCEPT {
    if (needsReserve()) return 0u;
    if (++mLast == 0u) ++mLast;
    return mLast;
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
                                        u16 seq, u32 now_ms, bool expire) FL_NO_EXCEPT {
    const size_t cap = table.size();
    size_t match = cap;
    size_t free_slot = cap;
    size_t oldest_slot = 0u;
    u32 oldest_age = 0u;
    for (size_t i = 0u; i < cap; ++i) {
        if (expire && table[i].mInUse &&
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
    if (!checkAndRecordDedup(dedup, msg.mSourceHash, msg.mSeq, now_ms, !sig_ok)) {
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
