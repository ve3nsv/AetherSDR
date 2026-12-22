// The MFJ-998 station link's message format and access-code proof (no socket).
#include "core/Mfj998Station.h"

#include <cstdio>

using namespace AetherSDR;
using namespace AetherSDR::Mfj998Station;

static int g_failed = 0;
static void check(const char* what, bool ok)
{
    std::printf("[%s] %s\n", ok ? " OK " : "FAIL", what);
    g_failed |= !ok;
}

int main()
{
    LineReader r;
    r.append(encode({ { "t", "a" } }) + "{\"t\":");
    auto m = r.next();
    check("a whole line is one message", m && m->value("t").toString() == QLatin1String("a"));
    check("half a line waits", !r.next() && !r.bad());
    r.append("\"b\"}\n");
    m = r.next();
    check("and is read when complete", m && m->value("t").toString() == QLatin1String("b"));
    r.append("hello\n");
    check("a line that is not JSON is bad", !r.next() && r.bad());
    r.reset();
    r.append(QByteArray(kMaxLoginLine + 1, 'x'));
    check("an endless line is bad before login", !r.next() && r.bad());

    const QByteArray a = newNonce(), b = newNonce();
    const QString code = QStringLiteral("ABCD-EFGH-JKMN-PQRS");
    check("random numbers differ", a != b && a.size() == 64);
    check("the same code gives the same proof", sameBytes(proof(code, "client", a, b), proof(code, "client", a, b)));
    check("another code does not", !sameBytes(proof(code, "client", a, b), proof(QStringLiteral("ABCD-EFGH-JKMN-PQRT"), "client", a, b)));
    check("a client's proof is no station's proof", !sameBytes(proof(code, "client", a, b), proof(code, "station", a, b)));
    check("a proof is good for one connection", !sameBytes(proof(code, "client", a, b), proof(code, "client", b, b)));
    check("a short code is refused", !validCode(QStringLiteral("ABC")) && validCode(code) && !validCode(QStringLiteral("ABCD EFGH")));

    bool all = true;
    for (int i = 0; i <= int(Mfj998::Control::StoreMemory); ++i) {
        const auto c = Mfj998::Control(i);
        const auto back = controlFromName(controlName(c));
        all = all && (c == Mfj998::Control::BypassToggle ? !back : back == c);
    }
    check("every control crosses by name, the raw bypass toggle never", all);
    check("an unknown control is refused", !controlFromName(QString()) && !controlFromName(QStringLiteral("bypassToggle")));
    return g_failed;
}
