// Log redaction for the Android Logs viewer / Copy (pure, no I/O). Account names and session secrets are replaced;
// everything that explains a failure (server host:port, crash frames, checkpoints, timing) is left exactly as logged.
//
// Two layers: (1) literal replacement of every KNOWN account string (the key as typed, the hub-spelled key, its ckey,
// lower-case and space/underscore variants; case-insensitive, whatever the surrounding format), then (2) format rules
// for the lines Fugue writes, which also catch accounts nobody told us about.
#pragma once
#include <QList>
#include <QRegularExpression>
#include <QString>
#include <QStringList>
#include <algorithm>

namespace fugue::shell::logredact {

inline const QString& note() {
    static const QString n = QStringLiteral("Account names and session secrets are redacted.");
    return n;
}

// Known account literals expanded to the spellings a log can contain, longest first. Names shorter than 3 characters are
// ignored (a literal replacement of "a" would shred the log).
inline QStringList expandKnownAccounts(const QStringList& known) {
    QStringList out;
    auto add = [&](const QString& s) {
        const QString t = s.trimmed();
        if (t.size() >= 3 && !out.contains(t, Qt::CaseInsensitive)) out << t;
    };
    for (const QString& k : known) {
        const QString t = k.trimmed();
        add(t);
        add(t.toLower());
        add(QString(t).replace(' ', '_'));
        add(QString(t).replace('_', ' '));
        QString ck;  // BYOND ckey: lower-case alphanumerics only
        for (const QChar c : t.toLower())
            if (c.isLetterOrNumber()) ck += c;
        add(ck);
    }
    std::stable_sort(out.begin(), out.end(), [](const QString& a, const QString& b) { return a.size() > b.size(); });
    return out;
}

// Word-bounded, case-insensitive patterns for the known accounts, compiled once per log.
inline QList<QRegularExpression> knownPatterns(const QStringList& knownAccounts) {
    QList<QRegularExpression> out;
    for (const QString& k : expandKnownAccounts(knownAccounts))
        out << QRegularExpression(QStringLiteral("(?<![A-Za-z0-9])") + QRegularExpression::escape(k) + QStringLiteral("(?![A-Za-z0-9])"),
                                  QRegularExpression::CaseInsensitiveOption);
    return out;
}

inline QString redactLine(QString line, const QList<QRegularExpression>& known = {}) {
    struct Rule {
        QRegularExpression re;
        QString with;
    };
    static const Rule rules[] = {
        // account=<key>: quoted, or up to the next " field=" / , ; ] ) / end of line (a key may contain spaces)
        {QRegularExpression(QStringLiteral("\\baccount=(?:\"[^\"]*\"|'[^']*'|[^\\s,;\\])][^\\n]*?(?=\\s+[A-Za-z][A-Za-z0-9_-]*=|[,;\\])]|$))")),
         QStringLiteral("account=<account>")},
        // identity-<ckey> files; the --identity-file option name is not an account
        {QRegularExpression(QStringLiteral("identity-(?!file\\b)[A-Za-z0-9_.@\\-]+")),
         QStringLiteral("identity-<account>")},
        // "[session] account login: ... record for <key> (...)"
        {QRegularExpression(QStringLiteral("(account login:[^\\n]*?\\bfor )[^\\n]+?(?= \\(|$)")),
         QStringLiteral("\\1<account>")},
        // "no cached identity for <key> (reason)"
        {QRegularExpression(QStringLiteral("(no cached identity for )[^\\n]+?(?= \\(|$)")), QStringLiteral("\\1<account>")},
        // "[app] account <key>: identity from ..." / "[app] account <key> (signed in through the pager): ..."
        {QRegularExpression(QStringLiteral(
             "(\\baccount )(?!login\\b)(?!<account>)[^\\n]{1,40}?(?=: identity from| \\(signed in through)")),
         QStringLiteral("\\1<account>")},
        // "signed-in account <key> has no usable identity (...)"
        {QRegularExpression(QStringLiteral("(\\bsigned-in account )[^\\n]{1,40}?(?= has no usable identity)")),
         QStringLiteral("\\1<account>")},
        // LocalOrigin base http://127.0.0.1:<port>/<secret>/ and any 32-hex path segment, however it is terminated
        {QRegularExpression(QStringLiteral("(/)[0-9a-fA-F]{32}(?=[/?#\"')\\]\\s]|$)")), QStringLiteral("\\1<secret>")},
        // A byond://host:port?params world link: the query is a token the world issued, hidden whole (a line cut in the
        // middle of the token is covered too). Same rule as pager/redact.h redactSecretParams, for logs written
        // before a site redacted at the source.
        {QRegularExpression(QStringLiteral("(byond://[^/?\\s\"']*[.:][^/?\\s\"']*/?\\?)[^\\s\"'#]*?(?=[:.,;)\\]]*(?:[\\s\"'#]|$))"),
                            QRegularExpression::CaseInsensitiveOption),
         QStringLiteral("\\1<params>")},
        // A parameter named like a secret after ? or & in any URL
        {QRegularExpression(QStringLiteral("([?&])(token|access_token|refresh_token|id_token|auth|auth_token|authorization|session|"
                                           "session_id|sessionid|sid|password|passwd|pass|pwd|secret|client_secret|api_key|apikey|"
                                           "ticket|jwt|sig|signature|cert|otp)=[^&\\s\"'#]*"),
                            QRegularExpression::CaseInsensitiveOption),
         QStringLiteral("\\1\\2=<redacted>")},
    };
    // /proc/self/maps lines (memory layout): never part of a shared log
    static const QRegularExpression mapsLine(QStringLiteral("^[0-9a-f]{8,16}-[0-9a-f]{8,16} [r-][w-][x-][ps-] "));
    if (mapsLine.match(line).hasMatch()) return QStringLiteral("<memory map line omitted>");
    for (const QRegularExpression& k : known) line.replace(k, QStringLiteral("<account>"));
    for (const Rule& r : rules) line.replace(r.re, r.with);
    return line;
}

// Redacts every line; prepends the one-line note. `knownAccounts` are raw names (expanded here).
inline QString redactLog(const QString& text, const QStringList& knownAccounts = {}) {
    const QList<QRegularExpression> known = knownPatterns(knownAccounts);
    QStringList lines = text.split('\n');
    for (QString& l : lines) l = redactLine(l, known);
    return note() + QLatin1Char('\n') + lines.join('\n');
}

}  // namespace fugue::shell::logredact
