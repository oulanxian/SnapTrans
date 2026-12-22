#include "translator.h"

#include "localserver.h"

#include <memory>

#include <QCryptographicHash>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPointer>
#include <QRandomGenerator>
#include <QSet>
#include <QTextDocumentFragment>
#include <QTimer>
#include <QUrlQuery>

namespace {
constexpr int kTimeoutMs = 15000;
constexpr int kLocalTimeoutMs = 180000; // 本地大模型生成较慢，给足时间
constexpr int kMaxTextChars = 60000;    // 超过此长度明确报错，不静默截断

// Hy-MT3 提示词使用完整语言名（中文提示用中文名）
QString localLangName(const QString& code)
{
    static const QHash<QString, QString> map{
        {QStringLiteral("zh"), QStringLiteral("中文")},
        {QStringLiteral("en"), QStringLiteral("英语")},
        {QStringLiteral("ja"), QStringLiteral("日语")},
        {QStringLiteral("ko"), QStringLiteral("韩语")},
        {QStringLiteral("fr"), QStringLiteral("法语")},
        {QStringLiteral("de"), QStringLiteral("德语")},
        {QStringLiteral("ru"), QStringLiteral("俄语")},
        {QStringLiteral("es"), QStringLiteral("西班牙语")},
    };
    return map.value(code, code);
}

QString localPrompt(const QString& text, const QString& targetCode)
{
    return QStringLiteral("将以下文本翻译为%1，注意只需要输出翻译后的结果，不要额外解释：\n\n%2")
        .arg(localLangName(targetCode), text);
}

QString providerLang(const QString& provider, const QString& code)
{
    if (code.isEmpty())
        return {};
    if (provider == QLatin1String("baidu")) {
        static const QHash<QString, QString> map{
            {QStringLiteral("zh"), QStringLiteral("zh")},
            {QStringLiteral("en"), QStringLiteral("en")},
            {QStringLiteral("ja"), QStringLiteral("jp")},
            {QStringLiteral("ko"), QStringLiteral("kor")},
            {QStringLiteral("fr"), QStringLiteral("fra")},
            {QStringLiteral("de"), QStringLiteral("de")},
            {QStringLiteral("ru"), QStringLiteral("ru")},
            {QStringLiteral("es"), QStringLiteral("spa")},
        };
        return map.value(code, code);
    }
    if (provider == QLatin1String("deepl"))
        return code.toUpper(); // ZH EN JA KO FR DE RU ES
    // google / mymemory
    return code == QLatin1String("zh") ? QStringLiteral("zh-CN") : code;
}

bool isKnownProvider(const QString& provider)
{
    return provider == QLatin1String("local") || provider == QLatin1String("google_free")
        || provider == QLatin1String("deepl") || provider == QLatin1String("baidu")
        || provider == QLatin1String("mymemory");
}

// 各引擎单片上限（字符数）：GET 接口受 URL 长度限制，MyMemory 约 500 字符，
// 本地受 8192 上下文限制（输入+输出），百度受 6000 字节限制
int chunkLimitFor(const QString& provider)
{
    if (provider == QLatin1String("mymemory"))
        return 450;
    if (provider == QLatin1String("google_free"))
        return 1200;
    if (provider == QLatin1String("baidu"))
        return 1500;
    if (provider == QLatin1String("local"))
        return 1500;
    return 10000; // deepl：POST JSON，上限宽松
}

// 中止的请求 reply 已关闭，readAll 会报警告；统一走这里
QByteArray readBody(QNetworkReply* reply)
{
    return reply->error() == QNetworkReply::OperationCanceledError ? QByteArray()
                                                                    : reply->readAll();
}

// 在线引擎错误：带 HTTP 状态与响应体片段，方便排障（不含请求密钥）
QString replyError(QNetworkReply* reply, const QByteArray& raw, const QString& name)
{
    const int http = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    QString msg = http > 0
        ? QStringLiteral("%1 请求失败（HTTP %2）：%3").arg(name).arg(http).arg(reply->errorString())
        : QStringLiteral("%1 请求失败：%2").arg(name, reply->errorString());
    const QString body = QString::fromUtf8(raw).simplified().left(300);
    if (!body.isEmpty())
        msg += QStringLiteral("；响应：%1").arg(body);
    return msg;
}

// ---------------------------------------------------------------------------
// 拉丁语系语言打分（en/fr/de/es）：停用词 + 变音符号。
// 拿不准时 detectLang 返回空走引擎 auto，绝不把法/德/西强行判成英语。
// ---------------------------------------------------------------------------
struct LatinScores {
    int en = 0, fr = 0, de = 0, es = 0;
};

const QSet<QString>& stopwords(const QString& lang)
{
    static const QHash<QString, QSet<QString>> all{
        {QStringLiteral("en"),
         {QStringLiteral("the"), QStringLiteral("of"), QStringLiteral("and"),
          QStringLiteral("a"), QStringLiteral("an"), QStringLiteral("in"),
          QStringLiteral("is"), QStringLiteral("are"), QStringLiteral("was"),
          QStringLiteral("were"), QStringLiteral("to"), QStringLiteral("for"),
          QStringLiteral("with"), QStringLiteral("on"), QStringLiteral("at"),
          QStringLiteral("by"), QStringLiteral("from"), QStringLiteral("this"),
          QStringLiteral("that"), QStringLiteral("it"), QStringLiteral("as"),
          QStringLiteral("be"), QStringLiteral("or"), QStringLiteral("not"),
          QStringLiteral("have"), QStringLiteral("has"), QStringLiteral("will"),
          QStringLiteral("would"), QStringLiteral("can"), QStringLiteral("could"),
          QStringLiteral("should"), QStringLiteral("you"), QStringLiteral("he"),
          QStringLiteral("she"), QStringLiteral("we"), QStringLiteral("they"),
          QStringLiteral("my"), QStringLiteral("your"), QStringLiteral("his"),
          QStringLiteral("her"), QStringLiteral("our"), QStringLiteral("their"),
          QStringLiteral("do"), QStringLiteral("does"), QStringLiteral("did"),
          QStringLiteral("but"), QStringLiteral("if"), QStringLiteral("then"),
          QStringLiteral("than"), QStringLiteral("into"), QStringLiteral("about"),
          QStringLiteral("over"), QStringLiteral("after"), QStringLiteral("before"),
          QStringLiteral("between"), QStringLiteral("through"), QStringLiteral("during"),
          QStringLiteral("each"), QStringLiteral("other"), QStringLiteral("more"),
          QStringLiteral("most"), QStringLiteral("many"), QStringLiteral("much"),
          QStringLiteral("very"), QStringLiteral("just"), QStringLiteral("hello"),
          QStringLiteral("thanks"), QStringLiteral("please"), QStringLiteral("what"),
          QStringLiteral("when"), QStringLiteral("where"), QStringLiteral("how"),
          QStringLiteral("why"), QStringLiteral("all"), QStringLiteral("any"),
          QStringLiteral("there"), QStringLiteral("here"), QStringLiteral("one"),
          QStringLiteral("two"), QStringLiteral("get"), QStringLiteral("make")}},
        {QStringLiteral("fr"),
         {QStringLiteral("le"), QStringLiteral("la"), QStringLiteral("les"),
          QStringLiteral("de"), QStringLiteral("des"), QStringLiteral("du"),
          QStringLiteral("un"), QStringLiteral("une"), QStringLiteral("et"),
          QStringLiteral("est"), QStringLiteral("sont"), QStringLiteral("dans"),
          QStringLiteral("que"), QStringLiteral("qui"), QStringLiteral("pour"),
          QStringLiteral("pas"), QStringLiteral("sur"), QStringLiteral("plus"),
          QStringLiteral("par"), QStringLiteral("au"), QStringLiteral("aux"),
          QStringLiteral("ce"), QStringLiteral("cette"), QStringLiteral("ces"),
          QStringLiteral("il"), QStringLiteral("elle"), QStringLiteral("nous"),
          QStringLiteral("vous"), QStringLiteral("ils"), QStringLiteral("elles"),
          QStringLiteral("je"), QStringLiteral("tu"), QStringLiteral("on"),
          QStringLiteral("ne"), QStringLiteral("se"), QStringLiteral("sa"),
          QStringLiteral("son"), QStringLiteral("ses"), QStringLiteral("leur"),
          QStringLiteral("leurs"), QStringLiteral("mais"), QStringLiteral("ou"),
          QStringLiteral("où"), QStringLiteral("donc"), QStringLiteral("car"),
          QStringLiteral("comme"), QStringLiteral("chez"), QStringLiteral("entre"),
          QStringLiteral("vers"), QStringLiteral("depuis"), QStringLiteral("pendant"),
          QStringLiteral("avant"), QStringLiteral("après"), QStringLiteral("aussi"),
          QStringLiteral("très"), QStringLiteral("même"), QStringLiteral("tout"),
          QStringLiteral("tous"), QStringLiteral("toute"), QStringLiteral("toutes"),
          QStringLiteral("être"), QStringLiteral("avoir"), QStringLiteral("fait"),
          QStringLiteral("faire"), QStringLiteral("peut"), QStringLiteral("veux"),
          QStringLiteral("merci"), QStringLiteral("bonjour"), QStringLiteral("oui"),
          QStringLiteral("non"), QStringLiteral("comment"), QStringLiteral("allez"),
          QStringLiteral("suis"), QStringLiteral("sommes"), QStringLiteral("êtes"),
          QStringLiteral("avec"), QStringLiteral("sans"), QStringLiteral("sous"),
          QStringLiteral("quand"), QStringLiteral("alors"), QStringLiteral("bien"),
          QStringLiteral("beaucoup"), QStringLiteral("peu"), QStringLiteral("déjà")}},
        {QStringLiteral("de"),
         {QStringLiteral("der"), QStringLiteral("die"), QStringLiteral("das"),
          QStringLiteral("den"), QStringLiteral("dem"), QStringLiteral("des"),
          QStringLiteral("ein"), QStringLiteral("eine"), QStringLiteral("einen"),
          QStringLiteral("einem"), QStringLiteral("einer"), QStringLiteral("und"),
          QStringLiteral("ist"), QStringLiteral("sind"), QStringLiteral("war"),
          QStringLiteral("waren"), QStringLiteral("in"), QStringLiteral("im"),
          QStringLiteral("am"), QStringLiteral("an"), QStringLiteral("auf"),
          QStringLiteral("für"), QStringLiteral("mit"), QStringLiteral("von"),
          QStringLiteral("zu"), QStringLiteral("zur"), QStringLiteral("zum"),
          QStringLiteral("bei"), QStringLiteral("nach"), QStringLiteral("aus"),
          QStringLiteral("über"), QStringLiteral("unter"), QStringLiteral("durch"),
          QStringLiteral("gegen"), QStringLiteral("ohne"), QStringLiteral("um"),
          QStringLiteral("als"), QStringLiteral("auch"), QStringLiteral("nicht"),
          QStringLiteral("sich"), QStringLiteral("es"), QStringLiteral("er"),
          QStringLiteral("sie"), QStringLiteral("wir"), QStringLiteral("ihr"),
          QStringLiteral("ich"), QStringLiteral("du"), QStringLiteral("man"),
          QStringLiteral("mein"), QStringLiteral("dein"), QStringLiteral("sein"),
          QStringLiteral("ihre"), QStringLiteral("unser"), QStringLiteral("euer"),
          QStringLiteral("dieser"), QStringLiteral("diese"), QStringLiteral("diesem"),
          QStringLiteral("jeden"), QStringLiteral("alle"), QStringLiteral("mehr"),
          QStringLiteral("sehr"), QStringLiteral("schon"), QStringLiteral("noch"),
          QStringLiteral("nur"), QStringLiteral("so"), QStringLiteral("wie"),
          QStringLiteral("wenn"), QStringLiteral("aber"), QStringLiteral("oder"),
          QStringLiteral("denn"), QStringLiteral("doch"), QStringLiteral("ja"),
          QStringLiteral("nein"), QStringLiteral("danke"), QStringLiteral("bitte"),
          QStringLiteral("guten"), QStringLiteral("morgen"), QStringLiteral("geht"),
          QStringLiteral("dir"), QStringLiteral("mir"), QStringLiteral("haben"),
          QStringLiteral("wird"), QStringLiteral("werden"), QStringLiteral("kann"),
          QStringLiteral("muss"), QStringLiteral("soll"), QStringLiteral("will")}},
        {QStringLiteral("es"),
         {QStringLiteral("el"), QStringLiteral("la"), QStringLiteral("los"),
          QStringLiteral("las"), QStringLiteral("de"), QStringLiteral("un"),
          QStringLiteral("una"), QStringLiteral("unos"), QStringLiteral("unas"),
          QStringLiteral("y"), QStringLiteral("o"), QStringLiteral("en"),
          QStringLiteral("es"), QStringLiteral("son"), QStringLiteral("está"),
          QStringLiteral("están"), QStringLiteral("que"), QStringLiteral("del"),
          QStringLiteral("se"), QStringLiteral("su"), QStringLiteral("al"),
          QStringLiteral("lo"), QStringLiteral("como"), QStringLiteral("más"),
          QStringLiteral("pero"), QStringLiteral("sus"), QStringLiteral("le"),
          QStringLiteral("ya"), QStringLiteral("este"), QStringLiteral("esta"),
          QStringLiteral("estos"), QStringLiteral("estas"), QStringLiteral("yo"),
          QStringLiteral("tú"), QStringLiteral("él"), QStringLiteral("ella"),
          QStringLiteral("nosotros"), QStringLiteral("vosotros"), QStringLiteral("ellos"),
          QStringLiteral("mi"), QStringLiteral("tu"), QStringLiteral("nuestro"),
          QStringLiteral("vuestro"), QStringLiteral("por"), QStringLiteral("para"),
          QStringLiteral("con"), QStringLiteral("sin"), QStringLiteral("sobre"),
          QStringLiteral("entre"), QStringLiteral("hasta"), QStringLiteral("desde"),
          QStringLiteral("donde"), QStringLiteral("cuando"), QStringLiteral("porque"),
          QStringLiteral("también"), QStringLiteral("muy"), QStringLiteral("bien"),
          QStringLiteral("gracias"), QStringLiteral("hola"), QStringLiteral("sí"),
          QStringLiteral("no"), QStringLiteral("cómo"), QStringLiteral("estás"),
          QStringLiteral("buenos"), QStringLiteral("días"), QStringLiteral("tardes"),
          QStringLiteral("tiene"), QStringLiteral("tienen"), QStringLiteral("puede"),
          QStringLiteral("quiere"), QStringLiteral("hacer"), QStringLiteral("todo"),
          QStringLiteral("todos"), QStringLiteral("mucho"), QStringLiteral("poco")}},
    };
    static const QSet<QString> empty;
    const auto it = all.constFind(lang);
    return it == all.constEnd() ? empty : it.value();
}

LatinScores latinScores(const QString& text)
{
    LatinScores s;
    QString word;
    const auto flush = [&] {
        if (word.isEmpty())
            return;
        if (stopwords(QStringLiteral("en")).contains(word))
            s.en += 2;
        if (stopwords(QStringLiteral("fr")).contains(word))
            s.fr += 2;
        if (stopwords(QStringLiteral("de")).contains(word))
            s.de += 2;
        if (stopwords(QStringLiteral("es")).contains(word))
            s.es += 2;
        word.clear();
    };
    for (const QChar c : text) {
        const ushort u = c.unicode();
        // 变音符号提示（强提示 2 分，法西共享的 é 各 1 分）
        switch (u) {
        case 0x00E4: case 0x00F6: case 0x00FC: case 0x00DF: // ä ö ü ß
        case 0x00C4: case 0x00D6: case 0x00DC:
            s.de += 2;
            break;
        case 0x00F1: case 0x00A1: case 0x00BF: // ñ ¡ ¿
        case 0x00E1: case 0x00ED: case 0x00F3: case 0x00FA: // á í ó ú
            s.es += 2;
            break;
        case 0x00E0: case 0x00E2: case 0x00E7: case 0x00E8: // à â ç è
        case 0x00EA: case 0x00EB: case 0x00EE: case 0x00EF: // ê ë î ï
        case 0x00F4: case 0x00F9: case 0x00FB: case 0x00FF: // ô ù û ÿ
        case 0x0153: case 0x00E6:                            // œ æ
            s.fr += 2;
            break;
        case 0x00E9: // é
            s.fr += 1;
            s.es += 1;
            break;
        default:
            break;
        }
        if (u < 0x0250 && c.isLetter()) {
            word += c.toLower();
        } else {
            flush();
        }
    }
    flush();
    return s;
}

// 置信判定：最高分 >= 4 且严格领先才返回语言；有法/德/西信号但不置信返回空（走 auto）；
// 只有英语信号或无信号返回 en（短英文/专有名词维持原行为）
QString decideLatin(const LatinScores& s)
{
    struct Cand { const char* code; int score; };
    const Cand cands[] = {{"en", s.en}, {"fr", s.fr}, {"de", s.de}, {"es", s.es}};
    const Cand* best = &cands[0];
    int second = 0;
    for (const Cand& c : cands) {
        if (c.score > best->score) {
            second = best->score;
            best = &c;
        } else if (c.score > second) {
            second = c.score;
        }
    }
    if (best->score >= 4 && best->score > second)
        return QString::fromLatin1(best->code);
    if (s.fr > 0 || s.de > 0 || s.es > 0)
        return {}; // 疑似法/德/西但拿不准：交给引擎 auto，不强制 en
    return QStringLiteral("en");
}

// MyMemory 必须显式源语言时的兜底猜测（取最高分，无信号退回 en）
QString bestGuessLatin(const QString& text)
{
    const LatinScores s = latinScores(text);
    QString best = QStringLiteral("en");
    int bestScore = s.en;
    const QPair<QString, int> rest[] = {{QStringLiteral("fr"), s.fr},
                                        {QStringLiteral("de"), s.de},
                                        {QStringLiteral("es"), s.es}};
    for (const auto& p : rest) {
        if (p.second > bestScore) {
            bestScore = p.second;
            best = p.first;
        }
    }
    return best;
}

// ---------------------------------------------------------------------------
// 长文本分片：段落 -> 句子 -> 硬切，尽量在自然边界断开；
// 每片记录其后分隔符，译文拼接时原样恢复
// ---------------------------------------------------------------------------
using Chunk = QPair<QString, QString>; // {文本, 其后分隔符}

QList<Chunk> hardSplit(const QString& text, int limit)
{
    QList<Chunk> out;
    QString rest = text;
    while (rest.size() > limit) {
        int cut = limit;
        QString sep;
        // 在末尾 20% 范围内找空格/逗号等软边界
        for (int i = limit - 1; i >= limit * 4 / 5; --i) {
            const QChar c = rest.at(i);
            if (c == QLatin1Char(' ') || c == QLatin1Char('\t')) {
                cut = i;
                sep = QStringLiteral(" ");
                break;
            }
            if (c == QChar(0xFF0C) || c == QLatin1Char(',') || c == QChar(0x3001)
                || c == QChar(0xFF1A) || c == QLatin1Char(':')) {
                cut = i + 1;
                break;
            }
        }
        out.append({rest.left(cut), sep});
        rest = rest.mid(cut + (sep.isEmpty() ? 0 : 1));
    }
    if (!rest.isEmpty())
        out.append({rest, QString()});
    return out;
}

QList<Chunk> sentenceSplit(const QString& text, int limit)
{
    QList<Chunk> pieces;
    int start = 0;
    const int n = text.size();
    for (int i = 0; i < n; ++i) {
        const QChar c = text.at(i);
        const bool ender = c == QChar(0x3002) || c == QChar(0xFF01) || c == QChar(0xFF1F)
            || c == QLatin1Char('!') || c == QLatin1Char('?') || c == QChar(0xFF1B)
            || c == QLatin1Char(';') || c == QChar(0x2026)
            || (c == QLatin1Char('.')
                && (i + 1 >= n || text.at(i + 1).isSpace()
                    || text.at(i + 1) == QLatin1Char('"')));
        if (!ender)
            continue;
        int j = i + 1;
        while (j < n && (text.at(j) == QLatin1Char(' ') || text.at(j) == QLatin1Char('\t')))
            ++j;
        pieces.append({text.mid(start, i + 1 - start), text.mid(i + 1, j - i - 1)});
        start = j;
        i = j - 1;
    }
    if (start < n)
        pieces.append({text.mid(start), QString()});

    QList<Chunk> out;
    for (const Chunk& p : pieces) {
        if (p.first.size() <= limit) {
            out.append(p);
        } else {
            QList<Chunk> sub = hardSplit(p.first, limit);
            if (!sub.isEmpty())
                sub.last().second = p.second;
            out += sub;
        }
    }
    return out;
}

QList<Chunk> splitChunks(const QString& text, int limit)
{
    if (text.size() <= limit)
        return {{text, QString()}};

    // 先按段落切（分隔符为连续换行）
    QList<Chunk> paragraphs;
    int start = 0;
    const int n = text.size();
    for (int i = 0; i < n; ++i) {
        if (text.at(i) != QLatin1Char('\n'))
            continue;
        int j = i;
        while (j < n && text.at(j) == QLatin1Char('\n'))
            ++j;
        paragraphs.append({text.mid(start, i - start), text.mid(i, j - i)});
        start = j;
        i = j - 1;
    }
    if (start < n)
        paragraphs.append({text.mid(start), QString()});

    QList<Chunk> pieces;
    for (const Chunk& p : paragraphs) {
        if (p.first.size() <= limit) {
            pieces.append(p);
        } else {
            QList<Chunk> sub = sentenceSplit(p.first, limit);
            if (!sub.isEmpty())
                sub.last().second = p.second;
            pieces += sub;
        }
    }

    // 贪心打包相邻小片，减少请求次数
    QList<Chunk> chunks;
    QString cur;
    QString curSep;
    for (const Chunk& p : pieces) {
        if (p.first.isEmpty()) {
            curSep += p.second;
            continue;
        }
        if (cur.isEmpty()) {
            cur = p.first;
            curSep = p.second;
        } else if (cur.size() + curSep.size() + p.first.size() <= limit) {
            cur += curSep + p.first;
            curSep = p.second;
        } else {
            chunks.append({cur, curSep});
            cur = p.first;
            curSep = p.second;
        }
    }
    if (!cur.isEmpty())
        chunks.append({cur, curSep});
    if (chunks.isEmpty())
        chunks.append({text, QString()});
    return chunks;
}
} // namespace

Translator::Translator(const QString& provider,
                       const QString& deeplKey,
                       const QString& baiduAppId,
                       const QString& baiduKey,
                       const QString& localModelPath,
                       int localThreads,
                       QObject* parent)
    : QObject(parent)
    , m_provider(provider.trimmed().toLower())
    , m_deeplKey(deeplKey.trimmed())     // 粘贴密钥常带首尾空格，必须 trim
    , m_baiduAppId(baiduAppId.trimmed())
    , m_baiduKey(baiduKey.trimmed())
    , m_localModelPath(localModelPath.trimmed())
    , m_localThreads(localThreads)
{
    m_nam = new QNetworkAccessManager(this);
    m_nam->setTransferTimeout(kTimeoutMs);

    // 本地推理服务在本机回环地址上，必须绕过系统/全局代理
    m_localNam = new QNetworkAccessManager(this);
    m_localNam->setProxy(QNetworkProxy(QNetworkProxy::NoProxy));
    m_localNam->setTransferTimeout(kLocalTimeoutMs);
}

QString Translator::normalizeLang(const QString& code)
{
    return code.trimmed().left(2).toLower();
}

QString Translator::detectLang(const QString& text)
{
    int kana = 0, hangul = 0, han = 0, cyr = 0, latin = 0;
    int latinWords = 0;
    bool inLatinWord = false;
    for (const QChar c : text) {
        const ushort u = c.unicode();
        const bool isLatin = (u >= 'A' && u <= 'Z') || (u >= 'a' && u <= 'z')
                             || (u >= 0x00C0 && u <= 0x024F);
        if (isLatin) {
            ++latin;
            if (!inLatinWord)
                ++latinWords;
        }
        inLatinWord = isLatin;
        if (u >= 0x3040 && u <= 0x30FF)
            ++kana;
        else if ((u >= 0xAC00 && u <= 0xD7AF) || (u >= 0x1100 && u <= 0x11FF)
                 || (u >= 0x3130 && u <= 0x318F))
            ++hangul;
        else if ((u >= 0x4E00 && u <= 0x9FFF) || (u >= 0x3400 && u <= 0x4DBF))
            ++han;
        else if (u >= 0x0400 && u <= 0x04FF)
            ++cyr;
    }
    if (kana > 0 && (kana >= 2 || kana * 2 >= han))
        return QStringLiteral("ja");
    if (hangul > 0 && hangul * 2 >= han)
        return QStringLiteral("ko");
    // 一个汉字 ≈ 一个词：中英混排（如“翻译 Ctrl+Enter”）按词数比较，避免被英文单词字母数压倒而误判为英语
    if (han > 0 && han >= latinWords && han >= cyr)
        return QStringLiteral("zh");
    if (cyr > 0 && cyr >= latin && cyr >= han)
        return QStringLiteral("ru");
    if (latin > 0)
        return decideLatin(latinScores(text)); // 法/德/西不强制 en，拿不准返回空走 auto
    if (han > 0)
        return QStringLiteral("zh");
    if (kana > 0)
        return QStringLiteral("ja");
    if (hangul > 0)
        return QStringLiteral("ko");
    if (cyr > 0)
        return QStringLiteral("ru");
    return {};
}

QString Translator::displayName(const QString& provider)
{
    const QString p = provider.trimmed().toLower();
    if (p == QLatin1String("local"))
        return QStringLiteral("本地混元 Hy-MT3");
    if (p == QLatin1String("google_free"))
        return QStringLiteral("Google 翻译");
    if (p == QLatin1String("deepl"))
        return QStringLiteral("DeepL");
    if (p == QLatin1String("baidu"))
        return QStringLiteral("百度翻译");
    if (p == QLatin1String("mymemory"))
        return QStringLiteral("MyMemory");
    return provider;
}

QString Translator::langDisplayName(const QString& code)
{
    const QString c = normalizeLang(code);
    if (c == QLatin1String("zh")) return QStringLiteral("中文");
    if (c == QLatin1String("en")) return QStringLiteral("英语");
    if (c == QLatin1String("ja")) return QStringLiteral("日语");
    if (c == QLatin1String("ko")) return QStringLiteral("韩语");
    if (c == QLatin1String("fr")) return QStringLiteral("法语");
    if (c == QLatin1String("de")) return QStringLiteral("德语");
    if (c == QLatin1String("ru")) return QStringLiteral("俄语");
    if (c == QLatin1String("es")) return QStringLiteral("西班牙语");
    return c.isEmpty() ? QStringLiteral("未知") : code;
}

QList<QPair<QString, QString>> Translator::languages()
{
    return {
        {QStringLiteral("中文（简体）"), QStringLiteral("zh")},
        {QStringLiteral("English"), QStringLiteral("en")},
        {QStringLiteral("日本語"), QStringLiteral("ja")},
        {QStringLiteral("한국어"), QStringLiteral("ko")},
        {QStringLiteral("Français"), QStringLiteral("fr")},
        {QStringLiteral("Deutsch"), QStringLiteral("de")},
        {QStringLiteral("Русский"), QStringLiteral("ru")},
        {QStringLiteral("Español"), QStringLiteral("es")},
    };
}

void Translator::setProxy(const QString& mode, const QString& host, int port)
{
    if (mode == QLatin1String("socks5"))
        m_nam->setProxy(QNetworkProxy(QNetworkProxy::Socks5Proxy, host, quint16(port)));
    else if (mode == QLatin1String("http"))
        m_nam->setProxy(QNetworkProxy(QNetworkProxy::HttpProxy, host, quint16(port)));
    else
        m_nam->setProxy(QNetworkProxy());
}

void Translator::remember(const QString& key, const QString& src, const QString& text)
{
    if (text.trimmed().isEmpty())
        return; // 空译文不缓存
    if (m_cache.size() >= 300)
        m_cache.clear();
    m_cache.insert(key, CacheEntry{src, text});
}

void Translator::trackReply(QNetworkReply* reply)
{
    m_inflight.removeAll(QPointer<QNetworkReply>());
    m_inflight.append(QPointer<QNetworkReply>(reply));
}

void Translator::abortInflight()
{
    const QList<QPointer<QNetworkReply>> replies = m_inflight;
    m_inflight.clear();
    for (const QPointer<QNetworkReply>& r : replies) {
        if (r && r->isRunning())
            r->abort();
    }
}

void Translator::cancel()
{
    ++m_seq; // 让所有未返回的请求结果失效
    abortInflight();
}

void Translator::translate(const QString& textIn, const QString& sourceLang,
                           const QString& targetLang, const QString& fallbackLang)
{
    const quint64 seq = ++m_seq; // 使之前未返回的请求结果失效
    abortInflight();             // 并真正中止旧请求，不让过期请求堵住本地推理/连接
    const QString text = textIn.trimmed();
    if (text.isEmpty()) {
        emit failed(QStringLiteral("没有可翻译的文本"));
        return;
    }
    if (text.size() > kMaxTextChars) {
        emit failed(QStringLiteral("文本过长（%1 字，上限 %2 字），请分段翻译")
                        .arg(text.size()).arg(kMaxTextChars));
        return;
    }
    if (!isKnownProvider(m_provider)) {
        emit failed(QStringLiteral("未知翻译引擎：%1，请在「设置 → 翻译」中重新选择")
                        .arg(m_provider.isEmpty() ? QStringLiteral("(空)") : m_provider));
        return;
    }

    const QString srcRaw = sourceLang.trimmed().toLower();
    const bool autoSrc = srcRaw.isEmpty() || srcRaw == QLatin1String("auto");
    QString src = autoSrc ? detectLang(text) : normalizeLang(srcRaw);
    // MyMemory 必须显式指定源语言；检测拿不准时用打分最高者兜底（不再一律 en）
    if (src.isEmpty() && m_provider == QLatin1String("mymemory"))
        src = bestGuessLatin(text);
    QString dst = normalizeLang(targetLang);
    if (dst.isEmpty())
        dst = QStringLiteral("zh");

    // 自动检测结果与目标语言相同：若文本混有汉字且目标不是中文，按中文源语言处理
    if (autoSrc && src == dst && dst != QLatin1String("zh")) {
        for (const QChar c : text) {
            const ushort u = c.unicode();
            if ((u >= 0x4E00 && u <= 0x9FFF) || (u >= 0x3400 && u <= 0x4DBF)) {
                src = QStringLiteral("zh");
                break;
            }
        }
    }

    const QString fb = normalizeLang(fallbackLang);
    if (!src.isEmpty() && src == dst)
        dst = fb.isEmpty() ? (src == QLatin1String("zh") ? QStringLiteral("en") : QStringLiteral("zh")) : fb;
    if (!src.isEmpty() && src == dst) {
        emit failed(QStringLiteral("源语言与目标语言相同，请切换目标语言（或修改“备用目标语言”）"));
        return;
    }

    // 缓存键含本地模型路径：换模型后不命中旧模型的译文
    const QString modelTag = m_provider == QLatin1String("local")
        ? LocalServer::resolveModelPath(m_localModelPath)
        : QString();
    const QString cacheKey = m_provider + QChar(0x1f) + modelTag + QChar(0x1f) + src
                             + QChar(0x1f) + dst + QChar(0x1f) + text;
    const auto it = m_cache.constFind(cacheKey);
    if (it != m_cache.constEnd()) {
        const CacheEntry e = it.value();
        QTimer::singleShot(0, this, [this, seq, e] {
            if (!stale(seq))
                emit translated(e.src, e.text);
        });
        return;
    }

    if (m_provider == QLatin1String("deepl") && m_deeplKey.isEmpty()) {
        emit failed(QStringLiteral("未配置 DeepL 密钥（设置 → 翻译 → DeepL 密钥）"));
        return;
    }
    if (m_provider == QLatin1String("baidu")
        && (m_baiduAppId.isEmpty() || m_baiduKey.isEmpty())) {
        emit failed(QStringLiteral("未配置百度翻译 APP ID / 密钥（设置 → 翻译）"));
        return;
    }

    runChunks(seq, splitChunks(text, chunkLimitFor(m_provider)), src, dst, cacheKey);
}

// 分片顺序翻译：任一片失败整单失败（不缓存半截译文），全部成功后按原分隔符拼接
void Translator::runChunks(quint64 seq, const QList<QPair<QString, QString>>& chunks,
                           const QString& sl, const QString& tl, const QString& cacheKey)
{
    struct State {
        QList<QPair<QString, QString>> chunks;
        QStringList results;
        QString srcOut;
        int index = 0;
    };
    auto state = std::make_shared<State>();
    state->chunks = chunks;
    state->srcOut = sl;

    auto next = std::make_shared<std::function<void()>>();
    *next = [this, seq, state, sl, tl, cacheKey, next] {
        if (stale(seq))
            return;
        if (state->index >= state->chunks.size()) {
            QString out;
            for (int i = 0; i < state->results.size(); ++i) {
                out += state->results.at(i);
                if (i + 1 < state->chunks.size())
                    out += state->chunks.at(i).second;
            }
            out = out.trimmed();
            if (out.isEmpty()) {
                emit failed(QStringLiteral("翻译结果为空"));
                return;
            }
            remember(cacheKey, state->srcOut, out);
            emit translated(state->srcOut, out);
            return;
        }
        const QString chunkText = state->chunks.at(state->index).first;
        startChunk(chunkText, sl, tl, seq,
                   [this, seq, state, next](bool ok, const QString& src, const QString& payload) {
                       if (stale(seq))
                           return;
                       if (!ok) {
                           emit failed(payload);
                           return;
                       }
                       if (state->index == 0 && !src.isEmpty())
                           state->srcOut = src;
                       state->results.append(payload.trimmed());
                       ++state->index;
                       (*next)();
                   });
    };
    (*next)();
}

void Translator::startChunk(const QString& text, const QString& sl, const QString& tl,
                            quint64 seq, DoneFn done)
{
    if (m_provider == QLatin1String("local"))
        startLocal(text, sl, tl, seq, std::move(done));
    else if (m_provider == QLatin1String("deepl"))
        startDeepl(text, sl, tl, seq, std::move(done));
    else if (m_provider == QLatin1String("baidu"))
        startBaidu(text, sl, tl, seq, std::move(done));
    else if (m_provider == QLatin1String("google_free"))
        startGoogle(text, sl, tl, seq, std::move(done));
    else
        startMyMemory(text, sl, tl, seq, std::move(done));
}

void Translator::startLocal(const QString& text, const QString& sl, const QString& tl,
                            quint64 seq, DoneFn done)
{
    const QString modelPath = m_localModelPath;
    const int threads = m_localThreads;

    QPointer<Translator> self(this);
    LocalServer::instance()->acquireEx(
        modelPath, threads,
        [self, text, sl, tl, seq, done](int port, const QString& apiKey, const QString& err) {
            if (!self)
                return;
            if (self->stale(seq)) {
                done(false, sl, QStringLiteral("请求已被新请求取代"));
                return;
            }
            if (!err.isEmpty()) {
                done(false, sl, err);
                return;
            }
            QJsonObject body{
                {QStringLiteral("model"), QStringLiteral("local")},
                {QStringLiteral("messages"),
                 QJsonArray{QJsonObject{
                     {QStringLiteral("role"), QStringLiteral("user")},
                     {QStringLiteral("content"), localPrompt(text, tl)},
                 }}},
                {QStringLiteral("temperature"), 0.7},
                {QStringLiteral("top_p"), 0.6},
                {QStringLiteral("top_k"), 20},
                {QStringLiteral("repeat_penalty"), 1.05},
                {QStringLiteral("max_tokens"), 4096},
                {QStringLiteral("stream"), false},
            };
            QNetworkRequest req(
                QUrl(QStringLiteral("http://127.0.0.1:%1/v1/chat/completions").arg(port)));
            req.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
            if (!apiKey.isEmpty())
                req.setRawHeader(QByteArrayLiteral("Authorization"),
                                 QByteArrayLiteral("Bearer ") + apiKey.toUtf8());
            QNetworkReply* reply =
                self->m_localNam->post(req, QJsonDocument(body).toJson(QJsonDocument::Compact));
            self->trackReply(reply);
            QObject::connect(reply, &QNetworkReply::finished, self.data(),
                             [self, reply, seq, sl, done] {
                                 const QByteArray raw = readBody(reply);
                                 const int http = reply->attribute(
                                     QNetworkRequest::HttpStatusCodeAttribute).toInt();
                                 const QNetworkReply::NetworkError netErr = reply->error();
                                 const QString errStr = reply->errorString();
                                 reply->deleteLater();
                                 if (!self)
                                     return;
                                 if (self->stale(seq)) {
                                     done(false, sl, QStringLiteral("请求已被新请求取代"));
                                     return;
                                 }
                                 if (netErr != QNetworkReply::NoError) {
                                     // 超时/连接断开/身份不符：服务可能假死，通知重启
                                     if (netErr == QNetworkReply::TimeoutError
                                         || netErr == QNetworkReply::ConnectionRefusedError
                                         || netErr == QNetworkReply::RemoteHostClosedError
                                         || http == 401 || http == 403)
                                         LocalServer::instance()->notifyUnhealthy();
                                     QString detail = errStr;
                                     const QString apiMsg =
                                         QJsonDocument::fromJson(raw).object()
                                             .value(QStringLiteral("error")).toObject()
                                             .value(QStringLiteral("message")).toString();
                                     if (!apiMsg.isEmpty())
                                         detail = apiMsg;
                                     else if (!raw.isEmpty())
                                         detail += QStringLiteral("；响应：%1")
                                                       .arg(QString::fromUtf8(raw)
                                                                .simplified().left(300));
                                     done(false, sl,
                                          QStringLiteral("本地翻译失败：%1").arg(detail));
                                     return;
                                 }
                                 const auto obj = QJsonDocument::fromJson(raw).object();
                                 const auto choices =
                                     obj.value(QStringLiteral("choices")).toArray();
                                 if (choices.isEmpty()) {
                                     done(false, sl,
                                          QStringLiteral("本地翻译返回异常（无 choices）：%1")
                                              .arg(QString::fromUtf8(raw).simplified().left(300)));
                                     return;
                                 }
                                 const auto choice = choices.at(0).toObject();
                                 const QString finishReason =
                                     choice.value(QStringLiteral("finish_reason")).toString();
                                 const QString out = choice.value(QStringLiteral("message"))
                                                         .toObject()
                                                         .value(QStringLiteral("content"))
                                                         .toString().trimmed();
                                 if (finishReason == QLatin1String("length")) {
                                     // 截断译文不当成功、更不缓存
                                     done(false, sl,
                                          QStringLiteral("本地翻译输出被截断（超出上下文或生成上限），"
                                                         "请缩短文本后重试"));
                                     return;
                                 }
                                 if (out.isEmpty()) {
                                     done(false, sl, QStringLiteral("本地翻译结果为空"));
                                     return;
                                 }
                                 done(true, sl, out);
                             });
        });
}

void Translator::startGoogle(const QString& text, const QString& sl, const QString& tl,
                             quint64 seq, DoneFn done)
{
    QUrl url(QStringLiteral("https://translate.googleapis.com/translate_a/single"));
    QUrlQuery q;
    q.addQueryItem(QStringLiteral("client"), QStringLiteral("gtx"));
    q.addQueryItem(QStringLiteral("sl"), sl.isEmpty() ? QStringLiteral("auto")
                                                      : providerLang(QStringLiteral("google_free"), sl));
    q.addQueryItem(QStringLiteral("tl"), providerLang(QStringLiteral("google_free"), tl));
    q.addQueryItem(QStringLiteral("dt"), QStringLiteral("t"));
    q.addQueryItem(QStringLiteral("q"), text);
    url.setQuery(q);

    QNetworkReply* reply = m_nam->get(QNetworkRequest(url));
    trackReply(reply);
    connect(reply, &QNetworkReply::finished, this, [this, reply, seq, sl, done] {
        const QByteArray raw = readBody(reply);
        const bool netOk = reply->error() == QNetworkReply::NoError;
        const QString err = netOk ? QString() : replyError(reply, raw, QStringLiteral("Google 翻译"));
        reply->deleteLater();
        if (stale(seq)) {
            done(false, sl, QStringLiteral("请求已被新请求取代"));
            return;
        }
        if (!netOk) {
            done(false, sl, err);
            return;
        }
        const auto arr = QJsonDocument::fromJson(raw).array();
        if (arr.isEmpty() || !arr.at(0).isArray()) {
            done(false, sl, QStringLiteral("Google 免费接口返回异常（可能被限制或网络不通）：%1")
                                .arg(QString::fromUtf8(raw).simplified().left(300)));
            return;
        }
        QString out;
        const auto segs = arr.at(0).toArray();
        for (const auto& v : segs) {
            const auto seg = v.toArray();
            if (!seg.isEmpty())
                out += seg.at(0).toString();
        }
        if (out.trimmed().isEmpty()) {
            done(false, sl, QStringLiteral("Google 翻译结果为空"));
            return;
        }
        QString srcOut = arr.size() > 2 ? normalizeLang(arr.at(2).toString()) : sl;
        if (srcOut.isEmpty())
            srcOut = sl;
        done(true, srcOut, out);
    });
}

void Translator::startDeepl(const QString& text, const QString& sl, const QString& tl,
                            quint64 seq, DoneFn done)
{
    const QString host = m_deeplKey.endsWith(QLatin1String(":fx"))
        ? QStringLiteral("https://api-free.deepl.com")
        : QStringLiteral("https://api.deepl.com");

    QNetworkRequest req(QUrl(host + QStringLiteral("/v2/translate")));
    req.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    req.setRawHeader(QByteArrayLiteral("Authorization"),
                     ("DeepL-Auth-Key " + m_deeplKey).toUtf8());

    QJsonObject body{
        {QStringLiteral("text"), QJsonArray{text}},
        {QStringLiteral("target_lang"), providerLang(QStringLiteral("deepl"), tl)},
    };
    if (!sl.isEmpty())
        body.insert(QStringLiteral("source_lang"), providerLang(QStringLiteral("deepl"), sl));

    QNetworkReply* reply = m_nam->post(req, QJsonDocument(body).toJson(QJsonDocument::Compact));
    trackReply(reply);
    connect(reply, &QNetworkReply::finished, this, [this, reply, seq, sl, done] {
        const QByteArray raw = readBody(reply);
        const bool netOk = reply->error() == QNetworkReply::NoError;
        const QString err = netOk ? QString() : replyError(reply, raw, QStringLiteral("DeepL"));
        reply->deleteLater();
        if (stale(seq)) {
            done(false, sl, QStringLiteral("请求已被新请求取代"));
            return;
        }
        if (!netOk) {
            done(false, sl, err);
            return;
        }
        const auto obj = QJsonDocument::fromJson(raw).object();
        const auto trs = obj.value(QStringLiteral("translations")).toArray();
        if (trs.isEmpty()) {
            done(false, sl, QStringLiteral("DeepL 返回异常：%1")
                                .arg(QString::fromUtf8(raw).simplified().left(300)));
            return;
        }
        const auto t0 = trs.at(0).toObject();
        QString srcOut = normalizeLang(t0.value(QStringLiteral("detected_source_language")).toString());
        if (srcOut.isEmpty())
            srcOut = sl;
        const QString out = t0.value(QStringLiteral("text")).toString();
        if (out.trimmed().isEmpty()) {
            done(false, sl, QStringLiteral("DeepL 翻译结果为空"));
            return;
        }
        done(true, srcOut, out);
    });
}

void Translator::startMyMemory(const QString& text, const QString& sl, const QString& tl,
                               quint64 seq, DoneFn done)
{
    // MyMemory 需要显式源语言（langpair=源|目标）；sl 已在 translate() 中兜底非空
    const QString fromCode = providerLang(QStringLiteral("mymemory"), sl);
    const QString toCode = providerLang(QStringLiteral("mymemory"), tl);

    QUrl url(QStringLiteral("https://api.mymemory.translated.net/get"));
    QUrlQuery q;
    q.addQueryItem(QStringLiteral("q"), text);
    q.addQueryItem(QStringLiteral("langpair"), fromCode + QLatin1Char('|') + toCode);
    url.setQuery(q);

    QNetworkReply* reply = m_nam->get(QNetworkRequest(url));
    trackReply(reply);
    connect(reply, &QNetworkReply::finished, this, [this, reply, seq, sl, done] {
        const QByteArray raw = readBody(reply);
        const bool netOk = reply->error() == QNetworkReply::NoError;
        const QString err = netOk ? QString() : replyError(reply, raw, QStringLiteral("MyMemory"));
        reply->deleteLater();
        if (stale(seq)) {
            done(false, sl, QStringLiteral("请求已被新请求取代"));
            return;
        }
        if (!netOk) {
            done(false, sl, err);
            return;
        }
        const auto obj = QJsonDocument::fromJson(raw).object();
        const auto rd = obj.value(QStringLiteral("responseData")).toObject();
        // responseStatus 可能是数字也可能是字符串（"200"），两种都要兼容
        const QJsonValue statusVal = obj.value(QStringLiteral("responseStatus"));
        const int status = statusVal.isString() ? statusVal.toString().toInt()
                                                : statusVal.toInt(-1);
        const QString details = obj.value(QStringLiteral("responseDetails")).toString();
        QString out = rd.value(QStringLiteral("translatedText")).toString();
        // 额度提示只认明确文案，不再用 QUOTA 子串误伤正常译文（如译文含 "quota" 一词）
        const bool quota = status == 429
            || details.contains(QLatin1String("MYMEMORY WARNING"), Qt::CaseInsensitive)
            || out.contains(QLatin1String("MYMEMORY WARNING"), Qt::CaseInsensitive)
            || out.contains(QLatin1String("USED ALL AVAILABLE FREE TRANSLATIONS"),
                            Qt::CaseInsensitive);
        if (quota) {
            done(false, sl, QStringLiteral("MyMemory 免费额度已用完，请稍后再试；"
                                           "或在设置 → 网络中配置代理后改用 Google / 百度翻译"));
            return;
        }
        if (status != 200) {
            done(false, sl, QStringLiteral("MyMemory 错误（状态 %1）：%2")
                                .arg(status)
                                .arg(details.isEmpty()
                                         ? QString::fromUtf8(raw).simplified().left(300)
                                         : details));
            return;
        }
        if (out.trimmed().isEmpty()) {
            done(false, sl, QStringLiteral("MyMemory 翻译结果为空"));
            return;
        }
        if (out.contains(QLatin1Char('&'))) // 解码 &#39; &quot; 等 HTML 实体
            out = QTextDocumentFragment::fromHtml(out).toPlainText();
        done(true, sl, out);
    });
}

void Translator::startBaidu(const QString& text, const QString& sl, const QString& tl,
                            quint64 seq, DoneFn done)
{
    const QString salt = QString::number(QRandomGenerator::global()->generate() & 0x7fffffff);
    const QString rawSign = m_baiduAppId + text + salt + m_baiduKey;
    const QString sign = QString::fromLatin1(
        QCryptographicHash::hash(rawSign.toUtf8(), QCryptographicHash::Md5).toHex());

    QUrlQuery q;
    q.addQueryItem(QStringLiteral("q"), text);
    q.addQueryItem(QStringLiteral("from"),
                   sl.isEmpty() ? QStringLiteral("auto")
                                : providerLang(QStringLiteral("baidu"), sl));
    q.addQueryItem(QStringLiteral("to"), providerLang(QStringLiteral("baidu"), tl));
    q.addQueryItem(QStringLiteral("appid"), m_baiduAppId);
    q.addQueryItem(QStringLiteral("salt"), salt);
    q.addQueryItem(QStringLiteral("sign"), sign);

    QNetworkRequest req(QUrl(QStringLiteral("https://fanyi-api.baidu.com/api/trans/vip/translate")));
    req.setHeader(QNetworkRequest::ContentTypeHeader,
                  QStringLiteral("application/x-www-form-urlencoded"));

    QNetworkReply* reply = m_nam->post(req, q.toString(QUrl::FullyEncoded).toUtf8());
    trackReply(reply);
    connect(reply, &QNetworkReply::finished, this, [this, reply, seq, sl, done] {
        const QByteArray raw = readBody(reply);
        const bool netOk = reply->error() == QNetworkReply::NoError;
        const QString err = netOk ? QString() : replyError(reply, raw, QStringLiteral("百度翻译"));
        reply->deleteLater();
        if (stale(seq)) {
            done(false, sl, QStringLiteral("请求已被新请求取代"));
            return;
        }
        if (!netOk) {
            done(false, sl, err);
            return;
        }
        const auto obj = QJsonDocument::fromJson(raw).object();
        if (obj.contains(QStringLiteral("error_code"))) {
            done(false, sl, QStringLiteral("百度翻译错误 %1: %2")
                                .arg(obj.value(QStringLiteral("error_code")).toVariant().toString(),
                                     obj.value(QStringLiteral("error_msg")).toString()));
            return;
        }
        const auto trs = obj.value(QStringLiteral("trans_result")).toArray();
        QStringList parts;
        for (const auto& v : trs)
            parts.append(v.toObject().value(QStringLiteral("dst")).toString());
        const QString out = parts.join(QLatin1Char('\n')).trimmed();
        if (out.isEmpty()) {
            done(false, sl, QStringLiteral("百度翻译结果为空"));
            return;
        }
        QString srcOut = normalizeLang(obj.value(QStringLiteral("from")).toString());
        if (srcOut.isEmpty())
            srcOut = sl;
        done(true, srcOut, out);
    });
}
