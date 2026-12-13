// Host test for the USB-setup %-encoding round trip.
//
// The installer page (docs/index.html) sends "@set ssid=..&pass=..&cal=.." with
// every value passed through JavaScript encodeURIComponent; the firmware splits
// on '&' / '=' and decodes each value with net::pctDecode (src/net_sync.cpp).
// Replies (@info ssid=, @saved cal=, @sync fail) go the other way through
// net::pctEncode and are read on the page with decodeURIComponent.
//
// !!! COPY TO KEEP IN SYNC !!!
// pctEncode/pctDecode below are copies of the bodies in src/net_sync.cpp
// (net::pctEncode / net::pctDecode), adapted from Arduino String to
// std::string because net_sync.cpp needs Arduino/WiFi headers. If you change
// them in src/, change them here too or this test is meaningless.
//
// Expected encodeURIComponent outputs were produced with node, e.g.
//   node -e "console.log(encodeURIComponent('https://.../someone%40gmail.com/...'))"
// Expected pctEncode outputs = encodeURIComponent plus escaping of !'()* (the
// firmware only leaves RFC 3986 unreserved chars A-Z a-z 0-9 - _ . ~ bare);
// each was checked with node: decodeURIComponent(expected) === original.
//
// Build (see .claude/skills/host-tests/SKILL.md):
//   export PATH="$HOME/.platformio/packages/toolchain-gccmingw32/bin:$PATH"
//   g++ -std=gnu++11 -O1 -Wall -Wextra test/pct_host_test.cpp -o "$TEMP/pct_test.exe" && "$TEMP/pct_test.exe"

#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>

// ---- copy of src/net_sync.cpp (String -> std::string) ----------------------
static std::string pctEncode(const std::string& in) {
  static const char* HEX_ = "0123456789ABCDEF";
  std::string out;
  for (size_t i = 0; i < in.length(); i++) {
    const uint8_t c = in[i];
    if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') out += (char)c;
    else { out += '%'; out += HEX_[c >> 4]; out += HEX_[c & 15]; }
  }
  return out;
}
static std::string pctDecode(const std::string& in) {
  std::string out;
  for (size_t i = 0; i < in.length(); i++) {
    char c = in[i];
    if (c == '%' && i + 2 < in.length() && isxdigit((uint8_t)in[i + 1]) && isxdigit((uint8_t)in[i + 2])) {
      char h[3] = {in[i + 1], in[i + 2], 0};
      out += (char)strtol(h, nullptr, 16); i += 2;
    } else out += (c == '+') ? ' ' : c;
  }
  return out;
}
// ---- end of copy ------------------------------------------------------------

static int gChecks = 0, gFailed = 0;

static void check(const char* name, const std::string& got, const std::string& want) {
  gChecks++;
  if (got == want) { printf("PASS %s\n", name); return; }
  gFailed++;
  printf("FAIL %s\n  want: \"%s\"\n  got:  \"%s\"\n", name, want.c_str(), got.c_str());
}

// Page -> firmware: original value, encodeURIComponent(original) from node.
struct Case { const char* name; const char* original; const char* jsEncoded; };

static const Case kDecode[] = {
  // Google secret address as copied from Calendar settings: already contains a
  // literal %40, which encodeURIComponent turns into %2540. Must stay %40.
  {"google secret url (literal %40)",
   "https://calendar.google.com/calendar/ical/someone%40gmail.com/private-0123456789abcdef0123456789abcdef/basic.ics",
   "https%3A%2F%2Fcalendar.google.com%2Fcalendar%2Fical%2Fsomeone%2540gmail.com%2Fprivate-0123456789abcdef0123456789abcdef%2Fbasic.ics"},
  {"google secret url (bare @)",
   "https://calendar.google.com/calendar/ical/someone@gmail.com/private-0123456789abcdef0123456789abcdef/basic.ics",
   "https%3A%2F%2Fcalendar.google.com%2Fcalendar%2Fical%2Fsomeone%40gmail.com%2Fprivate-0123456789abcdef0123456789abcdef%2Fbasic.ics"},
  {"group calendar secret url (%40)",
   "https://calendar.google.com/calendar/ical/abc123%40group.calendar.google.com/private-0123456789abcdef0123456789abcdef/basic.ics",
   "https%3A%2F%2Fcalendar.google.com%2Fcalendar%2Fical%2Fabc123%2540group.calendar.google.com%2Fprivate-0123456789abcdef0123456789abcdef%2Fbasic.ics"},
  {"group calendar public url (@)",
   "https://calendar.google.com/calendar/ical/abc123@group.calendar.google.com/public/basic.ics",
   "https%3A%2F%2Fcalendar.google.com%2Fcalendar%2Fical%2Fabc123%40group.calendar.google.com%2Fpublic%2Fbasic.ics"},
  {"webcal:// variant",
   "webcal://calendar.google.com/calendar/ical/someone%40gmail.com/private-0123456789abcdef0123456789abcdef/basic.ics",
   "webcal%3A%2F%2Fcalendar.google.com%2Fcalendar%2Fical%2Fsomeone%2540gmail.com%2Fprivate-0123456789abcdef0123456789abcdef%2Fbasic.ics"},
  // '+', '&', '=', '#' and already-escaped %2B/%26 inside the URL. A literal
  // '+' arrives as %2B, so the decoder's '+'->' ' rule must not touch it.
  {"query with + & = # and %2B %26",
   "https://example.com/cal.ics?a=1&b=x+y&c=%2B%26#frag",
   "https%3A%2F%2Fexample.com%2Fcal.ics%3Fa%3D1%26b%3Dx%2By%26c%3D%252B%2526%23frag"},
  // Spaces at both ends and inside (the page trims before sending, but the
  // decoder itself must be exact; trimming is applySettings' job).
  {"leading/trailing/inner spaces",
   "  https://example.com/a b.ics  ",
   "%20%20https%3A%2F%2Fexample.com%2Fa%20b.ics%20%20"},
  // Escape as the last 3 chars (boundary of the i + 2 < length test).
  {"trailing %25 escape", "100%", "100%25"},
  {"escaped malformed-looking text", "%zz%4", "%25zz%254"},
  {"plus sign", "a+b", "a%2Bb"},
  // UTF-8 SSID: encodeURIComponent emits UTF-8 bytes, decoder must rebuild them.
  {"utf-8 ssid", "Caf\xC3\xA9 WiFi \xE2\x98\x83", "Caf%C3%A9%20WiFi%20%E2%98%83"},
  // encodeURIComponent leaves !'()* bare; decoder must pass them through.
  {"js-unescaped punctuation", "!'()*~-_.", "!'()*~-_."},
  {"lowercase hex from other encoders", "a/b@c", "a%2fb%40c"},
};

// Firmware -> page: original, expected pctEncode output.
static const Case kEncode[] = {
  {"enc ssid with space", "Home WiFi", "Home%20WiFi"},
  {"enc utf-8 ssid", "Caf\xC3\xA9 WiFi \xE2\x98\x83", "Caf%C3%A9%20WiFi%20%E2%98%83"},
  {"enc status text", "sync ok: 12 events", "sync%20ok%3A%2012%20events"},
  {"enc parens", "bad URL (no https)", "bad%20URL%20%28no%20https%29"},
  {"enc + & = # %", "a+b&c=d#e%f", "a%2Bb%26c%3Dd%23e%25f"},
  {"enc punctuation", "!'()*~-_.", "%21%27%28%29%2A~-_."},
  {"enc tab", "x\ty", "x%09y"},
  {"enc google url",
   "https://calendar.google.com/calendar/ical/someone%40gmail.com/private-0123456789abcdef0123456789abcdef/basic.ics",
   "https%3A%2F%2Fcalendar.google.com%2Fcalendar%2Fical%2Fsomeone%2540gmail.com%2Fprivate-0123456789abcdef0123456789abcdef%2Fbasic.ics"},
};

// Simulate main.cpp serialCmdSet: split "k=v&k=v" on '&' then first '=', decode v.
static std::string setField(const std::string& args, const std::string& key) {
  size_t i = 0;
  while (i < args.size()) {
    size_t amp = args.find('&', i); if (amp == std::string::npos) amp = args.size();
    const std::string kv = args.substr(i, amp - i);
    const size_t eq = kv.find('=');
    const std::string k = eq == std::string::npos ? kv : kv.substr(0, eq);
    if (k == key) return eq == std::string::npos ? std::string() : pctDecode(kv.substr(eq + 1));
    i = amp + 1;
  }
  return "<missing>";
}

int main() {
  for (const Case& c : kDecode)
    check((std::string("dec ") + c.name).c_str(), pctDecode(c.jsEncoded), c.original);

  for (const Case& c : kEncode) {
    check(c.name, pctEncode(c.original), c.jsEncoded);
    check((std::string(c.name) + " (round trip)").c_str(), pctDecode(pctEncode(c.original)), c.original);
  }

  // Full @set line as the page builds it: `ssid=${enc(ssid)}&pass=${enc(pass)}&cal=${enc(cal)}`.
  // Values from the tables above (node encodeURIComponent).
  {
    const std::string args =
        "ssid=Caf%C3%A9%20WiFi%20%E2%98%83"
        "&pass=p%40ss%26w%3Drd%2B%23"   // node: encodeURIComponent("p@ss&w=rd+#")
        "&cal=https%3A%2F%2Fexample.com%2Fcal.ics%3Fa%3D1%26b%3Dx%2By%26c%3D%252B%2526%23frag";
    check("@set ssid", setField(args, "ssid"), "Caf\xC3\xA9 WiFi \xE2\x98\x83");
    check("@set pass", setField(args, "pass"), "p@ss&w=rd+#");
    check("@set cal", setField(args, "cal"), "https://example.com/cal.ics?a=1&b=x+y&c=%2B%26#frag");
  }

  // Malformed input (hand-typed in a serial monitor) must not crash or drop bytes:
  // incomplete/invalid escapes pass through unchanged.
  check("dec lone % at end", pctDecode("abc%"), "abc%");
  check("dec % + one hex at end", pctDecode("abc%4"), "abc%4");
  check("dec invalid hex", pctDecode("%zz%G1"), "%zz%G1");
  check("dec escape exactly at end", pctDecode("x%41"), "xA");

  printf("%d checks, %d failed\n", gChecks, gFailed);
  return gFailed ? 1 : 0;
}
