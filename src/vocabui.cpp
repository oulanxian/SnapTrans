#include "vocabui.h"

#include "appsettings.h"
#include "translator.h"
#include "uistyle.h"

#include <QComboBox>
#include <QFileDialog>
#include <QFrame>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QCursor>
#include <QGraphicsOpacityEffect>
#include <QGuiApplication>
#include <QLabel>
#include <QMenu>
#include <QMouseEvent>
#include <QPlainTextEdit>
#include <QScreen>
#include <QShortcut>
#include <QTextBlock>
#include <QTextCursor>
#include <QLineEdit>
#include <QListWidget>
#include <QNetworkAccessManager>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPointer>
#include <QProcess>
#include <QPropertyAnimation>
#include <QPushButton>
#include <QRandomGenerator>
#include <QStandardPaths>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>

namespace {

// 局部 QSS：B 浅色现代扁平（底 #F6F7F9、白卡发丝线 #E5E8EE、强调蓝
// #2F7CF6、选中浅蓝 #E8F1FE；圆角输入 8 / 卡片 14 / 弹窗 20）。
// 全局 UiStyle 已覆盖大部分控件，这里只补本模块的卡片与选择题按钮，
// 使卡片/面板脱离全局样式单独嵌入时也不走样。
const char* kVocabStyle = R"(
QWidget#vocabRoot { background: #F6F7F9; }
QWidget#vocabRoot[shellEmbedded="true"] { background: transparent; }
QWidget#vocabRoot[popup="true"] { background: #F6F7F9; border: 1px solid #E5E8EE; border-radius: 20px; }
QFrame#vocabCard { background: #FFFFFF; border: 1px solid #E5E8EE; border-radius: 14px; }
QFrame#vocabCard QLabel { background: transparent; }
QListWidget { background: #FFFFFF; border: none; border-radius: 14px; padding: 4px; outline: 0; }
QListWidget::item { padding: 8px 12px; border-radius: 8px; color: #1F2430; }
QListWidget::item:hover { background: #F0F3F8; }
QListWidget::item:selected { background: #E8F1FE; color: #1F66D6; }
QLabel#vocabWord { font-size: 24px; font-weight: 700; color: #1F2430; }
QLabel#vocabPhonetic { font-size: 13px; color: #8A93A3; }
QLabel#vocabBody { font-size: 13px; color: #2A2F3A; }
QLabel#vocabMuted { font-size: 12px; color: #9AA3B2; }
QLineEdit { background: #F6F7F9; border: 1px solid #E5E8EE; border-radius: 8px; padding: 8px 12px; color: #1F2430; }
QLineEdit:focus { background: #FFFFFF; border: 1px solid #2F7CF6; }
QPushButton#vocabChoice { text-align: left; padding: 10px 12px; background: #EEF0F4; border: none; border-radius: 8px; color: #1F2430; }
QPushButton#vocabChoice:hover { background: #E4E8EF; }
QPushButton#vocabChoice[correct="true"] { background: #E3F4E9; color: #177245; }
QPushButton#vocabChoice[wrong="true"] { background: #FDECEC; color: #B42318; }
)";

QLabel* bodyLabel(const QString& text, QWidget* parent)
{
    auto* l = new QLabel(text, parent);
    l->setObjectName(QStringLiteral("vocabBody"));
    l->setWordWrap(true);
    l->setTextInteractionFlags(Qt::TextSelectableByMouse);
    return l;
}

QLabel* mutedLabel(const QString& text, QWidget* parent)
{
    auto* l = new QLabel(text, parent);
    l->setObjectName(QStringLiteral("vocabMuted"));
    l->setWordWrap(true);
    return l;
}

QFrame* vocabCard(QWidget* parent)
{
    auto* f = new QFrame(parent);
    f->setObjectName(QStringLiteral("vocabCard"));
    return f;
}

QStringList jsonStringList(const QJsonValue& v)
{
    QStringList out;
    if (v.isArray()) {
        for (const QJsonValue& item : v.toArray()) {
            const QString s = item.toString().trimmed();
            if (!s.isEmpty())
                out.append(s);
        }
    } else if (v.isString() && !v.toString().trimmed().isEmpty()) {
        out.append(v.toString().trimmed());
    }
    return out;
}

// 内置基础词库（离线降级）：word|音标|义项1；义项2
// 只收高频常用词，保证未配 AI 时常见词能查到；查不到就明说并提示配 AI，
// 绝不拿相近词或编造释义糊弄。例句/搭配/AI 讲解本地词库不提供（留空），
// 卡片上会标注来源为「本地词库」。
const char* kLocalDict[] = {
    "ability|/əˈbɪləti/|n. 能力；才能", "able|/ˈeɪbl/|adj. 能够的；有能力的",
    "about|/əˈbaʊt/|prep. 关于；大约", "above|/əˈbʌv/|prep. 在…上方；超过",
    "accept|/əkˈsept/|v. 接受；认可", "accident|/ˈæksɪdənt/|n. 事故；意外",
    "account|/əˈkaʊnt/|n. 账户；说明；v. 解释", "achieve|/əˈtʃiːv/|v. 实现；取得",
    "across|/əˈkrɒs/|prep. 穿过；横过", "action|/ˈækʃn/|n. 行动；作用",
    "activity|/ækˈtɪvəti/|n. 活动", "actually|/ˈæktʃuəli/|adv. 实际上；事实上",
    "advice|/ədˈvaɪs/|n. 建议；忠告", "affect|/əˈfekt/|v. 影响",
    "afford|/əˈfɔːd/|v. 买得起；承担得起", "afraid|/əˈfreɪd/|adj. 害怕的",
    "agree|/əˈɡriː/|v. 同意；一致", "allow|/əˈlaʊ/|v. 允许",
    "almost|/ˈɔːlməʊst/|adv. 几乎；差不多", "alone|/əˈləʊn/|adj./adv. 独自的；单独地",
    "already|/ɔːlˈredi/|adv. 已经", "although|/ɔːlˈðəʊ/|conj. 虽然；尽管",
    "always|/ˈɔːlweɪz/|adv. 总是；一直", "amount|/əˈmaʊnt/|n. 数量；金额",
    "ancient|/ˈeɪnʃənt/|adj. 古代的；古老的", "answer|/ˈɑːnsə/|n./v. 回答；答案",
    "appear|/əˈpɪə/|v. 出现；似乎", "apply|/əˈplaɪ/|v. 申请；应用",
    "approach|/əˈprəʊtʃ/|v./n. 接近；方法", "area|/ˈeəriə/|n. 区域；面积",
    "argue|/ˈɑːɡjuː/|v. 争论；主张", "arrive|/əˈraɪv/|v. 到达",
    "article|/ˈɑːtɪkl/|n. 文章；物品", "artist|/ˈɑːtɪst/|n. 艺术家",
    "ask|/ɑːsk/|v. 问；请求", "attention|/əˈtenʃn/|n. 注意；关注",
    "available|/əˈveɪləbl/|adj. 可用的；可获得的", "avoid|/əˈvɔɪd/|v. 避免",
    "basic|/ˈbeɪsɪk/|adj. 基本的；基础的", "beautiful|/ˈbjuːtɪfl/|adj. 美丽的",
    "become|/bɪˈkʌm/|v. 变成；成为", "begin|/bɪˈɡɪn/|v. 开始",
    "behavior|/bɪˈheɪvjə/|n. 行为；举止", "believe|/bɪˈliːv/|v. 相信；认为",
    "benefit|/ˈbenɪfɪt/|n./v. 好处；受益", "besides|/bɪˈsaɪdz/|prep./adv. 除…之外；而且",
    "between|/bɪˈtwiːn/|prep. 在…之间", "beyond|/bɪˈjɒnd/|prep. 超出；在…那边",
    "borrow|/ˈbɒrəʊ/|v. 借入", "bother|/ˈbɒðə/|v. 打扰；烦恼",
    "bottom|/ˈbɒtəm/|n. 底部；adj. 底部的", "brain|/breɪn/|n. 大脑；头脑",
    "branch|/brɑːntʃ/|n. 分支；树枝", "brave|/breɪv/|adj. 勇敢的",
    "break|/breɪk/|v. 打破；n. 休息", "bridge|/brɪdʒ/|n. 桥；v. 架桥",
    "bright|/braɪt/|adj. 明亮的；聪明的", "bring|/brɪŋ/|v. 带来",
    "build|/bɪld/|v. 建造；建立", "business|/ˈbɪznəs/|n. 商业；生意",
    "busy|/ˈbɪzi/|adj. 忙碌的", "cancel|/ˈkænsl/|v. 取消",
    "careful|/ˈkeəfl/|adj. 小心的；仔细的", "carry|/ˈkæri/|v. 携带；搬运",
    "catch|/kætʃ/|v. 抓住；赶上", "cause|/kɔːz/|n. 原因；v. 导致",
    "certain|/ˈsɜːtn/|adj. 确定的；某些", "chance|/tʃɑːns/|n. 机会；可能性",
    "change|/tʃeɪndʒ/|v./n. 改变；变化", "cheap|/tʃiːp/|adj. 便宜的",
    "check|/tʃek/|v./n. 检查；核对", "choice|/tʃɔɪs/|n. 选择",
    "choose|/tʃuːz/|v. 选择", "clear|/klɪə/|adj. 清楚的；v. 清除",
    "close|/kləʊz/|v. 关闭；adj. 接近的", "cloud|/klaʊd/|n. 云；云端",
    "collect|/kəˈlekt/|v. 收集；收藏", "common|/ˈkɒmən/|adj. 常见的；共同的",
    "company|/ˈkʌmpəni/|n. 公司；陪伴", "compare|/kəmˈpeə/|v. 比较",
    "complete|/kəmˈpliːt/|adj. 完整的；v. 完成", "computer|/kəmˈpjuːtə/|n. 计算机；电脑",
    "concern|/kənˈsɜːn/|v./n. 涉及；担忧", "condition|/kənˈdɪʃn/|n. 条件；状况",
    "consider|/kənˈsɪdə/|v. 考虑；认为", "contain|/kənˈteɪn/|v. 包含；容纳",
    "continue|/kənˈtɪnjuː/|v. 继续", "control|/kənˈtrəʊl/|v./n. 控制",
    "correct|/kəˈrekt/|adj. 正确的；v. 纠正", "cost|/kɒst/|n./v. 成本；花费",
    "count|/kaʊnt/|v. 数；计数；n. 总数", "country|/ˈkʌntri/|n. 国家；乡村",
    "course|/kɔːs/|n. 课程；过程", "create|/kriˈeɪt/|v. 创造；创建",
    "culture|/ˈkʌltʃə/|n. 文化", "customer|/ˈkʌstəmə/|n. 顾客；客户",
    "danger|/ˈdeɪndʒə/|n. 危险", "decide|/dɪˈsaɪd/|v. 决定",
    "decision|/dɪˈsɪʒn/|n. 决定；决策", "deep|/diːp/|adj. 深的；adv. 深深地",
    "degree|/dɪˈɡriː/|n. 程度；学位；度", "depend|/dɪˈpend/|v. 依赖；取决于",
    "describe|/dɪˈskraɪb/|v. 描述", "design|/dɪˈzaɪn/|v./n. 设计",
    "detail|/ˈdiːteɪl/|n. 细节", "develop|/dɪˈveləp/|v. 发展；开发",
    "difference|/ˈdɪfrəns/|n. 区别；差异", "different|/ˈdɪfrənt/|adj. 不同的",
    "difficult|/ˈdɪfɪkəlt/|adj. 困难的", "direct|/dəˈrekt/|adj. 直接的；v. 指导",
    "discover|/dɪˈskʌvə/|v. 发现", "discuss|/dɪˈskʌs/|v. 讨论",
    "disease|/dɪˈziːz/|n. 疾病", "during|/ˈdjʊərɪŋ/|prep. 在…期间",
    "early|/ˈɜːli/|adj./adv. 早的；提前", "easily|/ˈiːzəli/|adv. 容易地",
    "education|/ˌedʒuˈkeɪʃn/|n. 教育", "effect|/ɪˈfekt/|n. 效果；影响",
    "effort|/ˈefət/|n. 努力", "either|/ˈaɪðə/|conj./adv. 或者；也（否定句）",
    "energy|/ˈenədʒi/|n. 能量；精力", "enjoy|/ɪnˈdʒɔɪ/|v. 享受；喜欢",
    "enough|/ɪˈnʌf/|adj./adv. 足够的；足够地", "enter|/ˈentə/|v. 进入",
    "environment|/ɪnˈvaɪrənmənt/|n. 环境", "especially|/ɪˈspeʃəli/|adv. 尤其；特别",
    "even|/ˈiːvn/|adv. 甚至；adj. 平的", "event|/ɪˈvent/|n. 事件；活动",
    "every|/ˈevri/|det. 每一个", "example|/ɪɡˈzɑːmpl/|n. 例子；榜样",
    "except|/ɪkˈsept/|prep. 除…之外", "expect|/ɪkˈspekt/|v. 期望；预料",
    "experience|/ɪkˈspɪəriəns/|n./v. 经验；经历", "explain|/ɪkˈspleɪn/|v. 解释",
    "express|/ɪkˈspres/|v. 表达；adj. 快速的", "fact|/fækt/|n. 事实",
    "fail|/feɪl/|v. 失败；不及格", "familiar|/fəˈmɪliə/|adj. 熟悉的",
    "famous|/ˈfeɪməs/|adj. 著名的", "feature|/ˈfiːtʃə/|n. 特点；功能",
    "feeling|/ˈfiːlɪŋ/|n. 感觉；情感", "figure|/ˈfɪɡə/|n. 数字；人物；v. 弄清",
    "finally|/ˈfaɪnəli/|adv. 最后；终于", "finish|/ˈfɪnɪʃ/|v. 完成；结束",
    "follow|/ˈfɒləʊ/|v. 跟随；遵循", "foreign|/ˈfɒrən/|adj. 外国的；外来的",
    "forget|/fəˈɡet/|v. 忘记", "forward|/ˈfɔːwəd/|adv. 向前；v. 转发",
    "free|/friː/|adj. 自由的；免费的", "frequent|/ˈfriːkwənt/|adj. 频繁的",
    "friend|/frend/|n. 朋友", "future|/ˈfjuːtʃə/|n./adj. 未来；将来的",
    "general|/ˈdʒenrəl/|adj. 一般的；总体的", "government|/ˈɡʌvənmənt/|n. 政府",
    "grow|/ɡrəʊ/|v. 生长；增长", "guess|/ɡes/|v./n. 猜测",
    "guide|/ɡaɪd/|n./v. 指南；引导", "habit|/ˈhæbɪt/|n. 习惯",
    "happen|/ˈhæpən/|v. 发生", "happy|/ˈhæpi/|adj. 快乐的",
    "hard|/hɑːd/|adj. 坚硬的；困难的；adv. 努力地", "health|/helθ/|n. 健康",
    "hear|/hɪə/|v. 听见；听说", "heart|/hɑːt/|n. 心脏；内心",
    "heavy|/ˈhevi/|adj. 重的；大量的", "history|/ˈhɪstri/|n. 历史",
    "however|/haʊˈevə/|adv. 然而；不过", "human|/ˈhjuːmən/|n./adj. 人；人类的",
    "idea|/aɪˈdɪə/|n. 想法；主意", "identify|/aɪˈdentɪfaɪ/|v. 识别；确认",
    "image|/ˈɪmɪdʒ/|n. 图像；形象", "imagine|/ɪˈmædʒɪn/|v. 想象",
    "important|/ɪmˈpɔːtnt/|adj. 重要的", "improve|/ɪmˈpruːv/|v. 改善；提高",
    "include|/ɪnˈkluːd/|v. 包括", "increase|/ɪnˈkriːs/|v./n. 增加；增长",
    "indeed|/ɪnˈdiːd/|adv. 确实；真的", "industry|/ˈɪndəstri/|n. 工业；行业",
    "information|/ˌɪnfəˈmeɪʃn/|n. 信息", "instead|/ɪnˈsted/|adv. 代替；反而",
    "interest|/ˈɪntrəst/|n. 兴趣；利息；v. 使感兴趣", "introduce|/ˌɪntrəˈdjuːs/|v. 介绍；引入",
    "issue|/ˈɪʃuː/|n. 问题；议题；v. 发布", "itself|/ɪtˈself/|pron. 它本身",
    "join|/dʒɔɪn/|v. 加入；连接", "journey|/ˈdʒɜːni/|n. 旅程；旅行",
    "knowledge|/ˈnɒlɪdʒ/|n. 知识", "language|/ˈlæŋɡwɪdʒ/|n. 语言",
    "large|/lɑːdʒ/|adj. 大的", "later|/ˈleɪtə/|adv. 后来；以后",
    "learn|/lɜːn/|v. 学习；得知", "leave|/liːv/|v. 离开；留下",
    "level|/ˈlevl/|n. 水平；级别", "library|/ˈlaɪbrəri/|n. 图书馆",
    "light|/laɪt/|n. 光；adj. 轻的；明亮的", "likely|/ˈlaɪkli/|adj./adv. 可能的；很可能",
    "limit|/ˈlɪmɪt/|n./v. 限制；限度", "listen|/ˈlɪsn/|v. 听",
    "local|/ˈləʊkl/|adj. 当地的；本地的", "manage|/ˈmænɪdʒ/|v. 管理；设法做到",
    "matter|/ˈmætə/|n. 事情；物质；v. 要紧", "mean|/miːn/|v. 意味着；打算；adj. 刻薄的",
    "measure|/ˈmeʒə/|v./n. 测量；措施", "memory|/ˈmeməri/|n. 记忆；内存",
    "mention|/ˈmenʃn/|v./n. 提及", "message|/ˈmesɪdʒ/|n. 消息；信息",
    "method|/ˈmeθəd/|n. 方法", "middle|/ˈmɪdl/|n./adj. 中间；中间的",
    "mind|/maɪnd/|n. 头脑；v. 介意", "minute|/ˈmɪnɪt/|n. 分钟；片刻",
    "modern|/ˈmɒdn/|adj. 现代的", "moment|/ˈməʊmənt/|n. 时刻；片刻",
    "money|/ˈmʌni/|n. 钱", "month|/mʌnθ/|n. 月份",
    "morning|/ˈmɔːnɪŋ/|n. 早晨；上午", "mostly|/ˈməʊstli/|adv. 主要地；多半",
    "move|/muːv/|v. 移动；搬家", "music|/ˈmjuːzɪk/|n. 音乐",
    "nature|/ˈneɪtʃə/|n. 自然；本性", "nearly|/ˈnɪəli/|adv. 几乎；差不多",
    "necessary|/ˈnesəsəri/|adj. 必要的", "network|/ˈnetwɜːk/|n. 网络",
    "never|/ˈnevə/|adv. 从不；永不", "notice|/ˈnəʊtɪs/|v./n. 注意到；通知",
    "number|/ˈnʌmbə/|n. 数字；数量", "object|/ˈɒbdʒɪkt/|n. 物体；目标",
    "offer|/ˈɒfə/|v./n. 提供；出价", "often|/ˈɒfn/|adv. 经常",
    "online|/ˌɒnˈlaɪn/|adj./adv. 在线的；在线地", "open|/ˈəʊpən/|v. 打开；adj. 开放的",
    "operate|/ˈɒpəreɪt/|v. 操作；运行", "opinion|/əˈpɪnjən/|n. 意见；看法",
    "opportunity|/ˌɒpəˈtjuːnəti/|n. 机会", "order|/ˈɔːdə/|n./v. 顺序；订单；订购",
    "other|/ˈʌðə/|det./pron. 其他的；另一个", "owner|/ˈəʊnə/|n. 主人；所有者",
    "page|/peɪdʒ/|n. 页；页面", "paper|/ˈpeɪpə/|n. 纸；论文；报纸",
    "parent|/ˈpeərənt/|n. 父母；家长", "particular|/pəˈtɪkjələ/|adj. 特别的；特定的",
    "partner|/ˈpɑːtnə/|n. 伙伴；合伙人", "pass|/pɑːs/|v. 通过；传递",
    "patient|/ˈpeɪʃnt/|n. 病人；adj. 有耐心的", "pattern|/ˈpætn/|n. 模式；图案",
    "people|/ˈpiːpl/|n. 人们；人民", "perhaps|/pəˈhæps/|adv. 也许；可能",
    "period|/ˈpɪəriəd/|n. 时期；句号", "person|/ˈpɜːsn/|n. 人",
    "phone|/fəʊn/|n. 电话；手机", "picture|/ˈpɪktʃə/|n. 图片；照片",
    "piece|/piːs/|n. 一片；一件", "place|/pleɪs/|n. 地方；v. 放置",
    "plan|/plæn/|n./v. 计划", "please|/pliːz/|adv. 请；v. 使高兴",
    "point|/pɔɪnt/|n. 点；要点；v. 指向", "policy|/ˈpɒləsi/|n. 政策；方针",
    "popular|/ˈpɒpjələ/|adj. 流行的；受欢迎的", "possible|/ˈpɒsəbl/|adj. 可能的",
    "power|/ˈpaʊə/|n. 力量；权力；电力", "practice|/ˈpræktɪs/|n./v. 练习；实践",
    "prepare|/prɪˈpeə/|v. 准备", "present|/ˈpreznt/|adj. 现在的；n. 礼物；v. 呈现",
    "pressure|/ˈpreʃə/|n. 压力", "pretty|/ˈprɪti/|adj. 漂亮的；adv. 相当",
    "prevent|/prɪˈvent/|v. 阻止；预防", "price|/praɪs/|n. 价格",
    "private|/ˈpraɪvət/|adj. 私人的；私密的", "probably|/ˈprɒbəbli/|adv. 很可能；大概",
    "problem|/ˈprɒbləm/|n. 问题；难题", "process|/ˈprəʊses/|n./v. 过程；处理",
    "produce|/prəˈdjuːs/|v. 生产；产生", "product|/ˈprɒdʌkt/|n. 产品",
    "program|/ˈprəʊɡræm/|n. 程序；节目", "project|/ˈprɒdʒekt/|n. 项目；工程",
    "promise|/ˈprɒmɪs/|v./n. 承诺；保证", "protect|/prəˈtekt/|v. 保护",
    "provide|/prəˈvaɪd/|v. 提供", "public|/ˈpʌblɪk/|adj. 公共的；n. 公众",
    "purpose|/ˈpɜːpəs/|n. 目的；用途", "quality|/ˈkwɒləti/|n. 质量；品质",
    "question|/ˈkwestʃən/|n./v. 问题；质疑", "quickly|/ˈkwɪkli/|adv. 迅速地",
    "quite|/kwaɪt/|adv. 相当；十分", "raise|/reɪz/|v. 举起；提高；筹集",
    "rather|/ˈrɑːðə/|adv. 相当；宁愿", "reach|/riːtʃ/|v. 到达；伸手够到",
    "read|/riːd/|v. 阅读", "ready|/ˈredi/|adj. 准备好的",
    "real|/rɪəl/|adj. 真实的；真正的", "realize|/ˈrɪəlaɪz/|v. 意识到；实现",
    "really|/ˈrɪəli/|adv. 真的；非常", "reason|/ˈriːzn/|n. 原因；理由",
    "receive|/rɪˈsiːv/|v. 收到；接收", "recent|/ˈriːsnt/|adj. 最近的",
    "record|/ˈrekɔːd/|n. 记录；v. 记录；录制", "reduce|/rɪˈdjuːs/|v. 减少；降低",
    "reflect|/rɪˈflekt/|v. 反映；反射；思考", "refuse|/rɪˈfjuːz/|v. 拒绝",
    "region|/ˈriːdʒən/|n. 地区；区域", "remember|/rɪˈmembə/|v. 记得；记住",
    "remove|/rɪˈmuːv/|v. 移除；删除", "report|/rɪˈpɔːt/|n./v. 报告",
    "require|/rɪˈkwaɪə/|v. 需要；要求", "research|/rɪˈsɜːtʃ/|n./v. 研究",
    "resource|/rɪˈsɔːs/|n. 资源", "respond|/rɪˈspɒnd/|v. 回应；反应",
    "responsible|/rɪˈspɒnsəbl/|adj. 负责的；有责任的", "result|/rɪˈzʌlt/|n. 结果；v. 导致",
    "return|/rɪˈtɜːn/|v./n. 返回；归还", "review|/rɪˈvjuː/|v./n. 复习；审查；评论",
    "right|/raɪt/|adj. 正确的；右边的；n. 权利", "rise|/raɪz/|v. 上升；n. 上涨",
    "risk|/rɪsk/|n./v. 风险；冒险", "role|/rəʊl/|n. 角色；作用",
    "rule|/ruːl/|n. 规则；v. 统治", "safe|/seɪf/|adj. 安全的",
    "save|/seɪv/|v. 保存；拯救；节省", "school|/skuːl/|n. 学校",
    "science|/ˈsaɪəns/|n. 科学", "screen|/skriːn/|n. 屏幕；v. 筛选",
    "search|/sɜːtʃ/|v./n. 搜索；寻找", "season|/ˈsiːzn/|n. 季节",
    "second|/ˈsekənd/|n. 秒；det. 第二的", "section|/ˈsekʃn/|n. 部分；章节",
    "security|/sɪˈkjʊərəti/|n. 安全；安保", "seem|/siːm/|v. 似乎；好像",
    "select|/sɪˈlekt/|v. 选择；挑选", "sell|/sel/|v. 出售；卖",
    "send|/send/|v. 发送；寄出", "sense|/sens/|n. 感觉；意义；v. 察觉",
    "sentence|/ˈsentəns/|n. 句子；判决", "separate|/ˈsepərət/|adj. 分开的；v. 分离",
    "serious|/ˈsɪəriəs/|adj. 严肃的；严重的", "serve|/sɜːv/|v. 服务；端上",
    "service|/ˈsɜːvɪs/|n. 服务", "several|/ˈsevrəl/|det. 几个；若干",
    "share|/ʃeə/|v. 分享；n. 份额", "short|/ʃɔːt/|adj. 短的；矮的",
    "show|/ʃəʊ/|v. 展示；表明；n. 演出", "similar|/ˈsɪmələ/|adj. 相似的",
    "simple|/ˈsɪmpl/|adj. 简单的", "simply|/ˈsɪmpli/|adv. 仅仅；简单地",
    "since|/sɪns/|prep./conj. 自从；因为", "single|/ˈsɪŋɡl/|adj. 单个的；单身的",
    "situation|/ˌsɪtʃuˈeɪʃn/|n. 情况；形势", "skill|/skɪl/|n. 技能",
    "social|/ˈsəʊʃl/|adj. 社会的；社交的", "society|/səˈsaɪəti/|n. 社会",
    "software|/ˈsɒftweə/|n. 软件", "solution|/səˈluːʃn/|n. 解决方案；溶液",
    "solve|/sɒlv/|v. 解决", "sometimes|/ˈsʌmtaɪmz/|adv. 有时",
    "sound|/saʊnd/|n. 声音；v. 听起来", "source|/sɔːs/|n. 来源；源头",
    "space|/speɪs/|n. 空间；太空", "speak|/spiːk/|v. 说话；讲（语言）",
    "special|/ˈspeʃl/|adj. 特别的；特殊的", "specific|/spəˈsɪfɪk/|adj. 具体的；特定的",
    "speech|/spiːtʃ/|n. 演讲；言语", "spend|/spend/|v. 花费；度过",
    "standard|/ˈstændəd/|n. 标准；adj. 标准的", "start|/stɑːt/|v./n. 开始；出发",
    "state|/steɪt/|n. 状态；国家；v. 陈述", "station|/ˈsteɪʃn/|n. 车站；站台",
    "stay|/steɪ/|v. 停留；保持", "step|/step/|n. 步；步骤；v. 踩",
    "still|/stɪl/|adv. 仍然；adj. 静止的", "stop|/stɒp/|v. 停止；n. 车站",
    "store|/stɔː/|n. 商店；v. 存储", "story|/ˈstɔːri/|n. 故事",
    "strategy|/ˈstrætədʒi/|n. 策略；战略", "street|/striːt/|n. 街道",
    "strong|/strɒŋ/|adj. 强壮的；强烈的", "structure|/ˈstrʌktʃə/|n. 结构",
    "student|/ˈstjuːdnt/|n. 学生", "study|/ˈstʌdi/|v./n. 学习；研究",
    "subject|/ˈsʌbdʒɪkt/|n. 主题；科目；主语", "success|/səkˈses/|n. 成功",
    "such|/sʌtʃ/|det. 这样的；如此的", "suddenly|/ˈsʌdənli/|adv. 突然地",
    "suffer|/ˈsʌfə/|v. 遭受；受苦", "suggest|/səˈdʒest/|v. 建议；表明",
    "support|/səˈpɔːt/|v./n. 支持；支撑", "suppose|/səˈpəʊz/|v. 假设；认为",
    "surface|/ˈsɜːfɪs/|n. 表面", "surprise|/səˈpraɪz/|n./v. 惊讶；使惊讶",
    "system|/ˈsɪstəm/|n. 系统；制度", "table|/ˈteɪbl/|n. 桌子；表格",
    "take|/teɪk/|v. 拿；带；花费（时间）", "talk|/tɔːk/|v./n. 谈话",
    "target|/ˈtɑːɡɪt/|n. 目标；靶子", "task|/tɑːsk/|n. 任务",
    "teach|/tiːtʃ/|v. 教；教学", "team|/tiːm/|n. 团队；队伍",
    "technology|/tekˈnɒlədʒi/|n. 技术；科技", "tell|/tel/|v. 告诉；讲述",
    "term|/tɜːm/|n. 术语；学期；期限", "test|/test/|n./v. 测试；考试",
    "text|/tekst/|n. 文本；短信", "theory|/ˈθɪəri/|n. 理论",
    "therefore|/ˈðeəfɔː/|adv. 因此；所以", "think|/θɪŋk/|v. 想；认为",
    "thought|/θɔːt/|n. 想法；思想", "through|/θruː/|prep. 穿过；通过",
    "throw|/θrəʊ/|v. 扔；抛", "together|/təˈɡeðə/|adv. 一起",
    "tool|/tuːl/|n. 工具", "topic|/ˈtɒpɪk/|n. 话题；主题",
    "total|/ˈtəʊtl/|adj./n. 总的；总计", "touch|/tʌtʃ/|v./n. 触摸；接触",
    "toward|/təˈwɔːd/|prep. 朝向；对于", "trade|/treɪd/|n./v. 贸易；交易",
    "traditional|/trəˈdɪʃənl/|adj. 传统的", "traffic|/ˈtræfɪk/|n. 交通；流量",
    "train|/treɪn/|n. 火车；v. 训练", "translate|/trænzˈleɪt/|v. 翻译",
    "travel|/ˈtrævl/|v./n. 旅行", "treat|/triːt/|v. 对待；治疗；n. 款待",
    "trouble|/ˈtrʌbl/|n. 麻烦；困难", "true|/truː/|adj. 真的；真实的",
    "trust|/trʌst/|v./n. 信任", "try|/traɪ/|v. 尝试；努力",
    "turn|/tɜːn/|v. 转动；变成；n. 轮次", "type|/taɪp/|n. 类型；v. 打字",
    "understand|/ˌʌndəˈstænd/|v. 理解；明白", "unit|/ˈjuːnɪt/|n. 单位；单元",
    "until|/ənˈtɪl/|prep./conj. 直到…为止", "update|/ˌʌpˈdeɪt/|v./n. 更新",
    "upon|/əˈpɒn/|prep. 在…上；一…就", "use|/juːz/|v. 使用；n. 用途",
    "useful|/ˈjuːsfl/|adj. 有用的", "user|/ˈjuːzə/|n. 用户",
    "usually|/ˈjuːʒuəli/|adv. 通常", "value|/ˈvæljuː/|n. 价值；v. 重视",
    "various|/ˈveəriəs/|adj. 各种各样的", "version|/ˈvɜːʃn/|n. 版本",
    "video|/ˈvɪdiəʊ/|n. 视频；录像", "view|/vjuː/|n. 视图；观点；v. 查看",
    "village|/ˈvɪlɪdʒ/|n. 村庄", "visit|/ˈvɪzɪt/|v./n. 参观；访问",
    "voice|/vɔɪs/|n. 声音；嗓音", "wait|/weɪt/|v. 等待",
    "walk|/wɔːk/|v./n. 走；散步", "want|/wɒnt/|v. 想要；需要",
    "watch|/wɒtʃ/|v. 观看；n. 手表", "water|/ˈwɔːtə/|n. 水；v. 浇水",
    "way|/weɪ/|n. 方法；道路；方面", "weather|/ˈweðə/|n. 天气",
    "website|/ˈwebsaɪt/|n. 网站", "week|/wiːk/|n. 周；星期",
    "weight|/weɪt/|n. 重量；体重", "welcome|/ˈwelkəm/|v./adj. 欢迎；受欢迎的",
    "whether|/ˈweðə/|conj. 是否", "while|/waɪl/|conj. 当…时；然而；n. 一会儿",
    "whole|/həʊl/|adj. 整个的；n. 整体", "window|/ˈwɪndəʊ/|n. 窗户；窗口",
    "wish|/wɪʃ/|v./n. 希望；愿望", "within|/wɪˈðɪn/|prep. 在…之内",
    "without|/wɪˈðaʊt/|prep. 没有；不带", "wonder|/ˈwʌndə/|v. 想知道；n. 奇迹",
    "word|/wɜːd/|n. 单词；话语", "work|/wɜːk/|v./n. 工作；运转",
    "world|/wɜːld/|n. 世界", "worry|/ˈwʌri/|v./n. 担心；忧虑",
    "write|/raɪt/|v. 写；写作", "wrong|/rɒŋ/|adj. 错误的；adv. 错地",
    "year|/jɪə/|n. 年", "young|/jʌŋ/|adj. 年轻的",
};

} // namespace

VocabEntry DictResult::toEntry(const QString& context) const
{
    VocabEntry e;
    e.word = word;
    e.phonetic = phonetic;
    e.meanings = meanings;
    e.example = example;
    e.exampleZh = exampleZh;
    e.context = context;
    e.collocations = collocations;
    e.forms = forms;
    e.aiNote = aiNote;
    return e;
}

int vocabLocalDictSize()
{
    return int(sizeof(kLocalDict) / sizeof(kLocalDict[0]));
}

DictResult vocabLookupLocal(const QString& word)
{
    DictResult r;
    r.word = word.trimmed();
    const QString key = r.word.toLower();
    for (const char* line : kLocalDict) {
        const QString s = QString::fromUtf8(line);
        const int p1 = s.indexOf(QLatin1Char('|'));
        if (p1 < 0 || s.left(p1) != key)
            continue;
        const int p2 = s.indexOf(QLatin1Char('|'), p1 + 1);
        if (p2 < 0)
            break;
        r.phonetic = s.mid(p1 + 1, p2 - p1 - 1);
        r.meanings = s.mid(p2 + 1).split(QStringLiteral("；"), Qt::SkipEmptyParts);
        r.source = DictResult::Source::Local;
        r.found = !r.meanings.isEmpty();
        r.message = QStringLiteral("本地词库（离线基础释义，无例句/搭配；"
                                   "配置 AI 模型可获得完整词条）");
        return r;
    }
    return r; // found=false，message 留空由调用方组织
}

DictResult vocabParseAiDict(const QString& aiText, const QString& word)
{
    DictResult r;
    r.word = word.trimmed();
    // 容忍模型输出 ```json 围栏或前后解释文字：截取第一个 {...} 块
    const int begin = aiText.indexOf(QLatin1Char('{'));
    const int end = aiText.lastIndexOf(QLatin1Char('}'));
    if (begin < 0 || end <= begin) {
        r.message = QStringLiteral("AI 返回的内容里没有可解析的词条 JSON"
                                   "（响应摘要：%1）")
                        .arg(aiText.trimmed().left(120));
        return r;
    }
    QJsonParseError parseErr;
    const QJsonDocument doc = QJsonDocument::fromJson(
        aiText.mid(begin, end - begin + 1).toUtf8(), &parseErr);
    if (doc.isNull() || !doc.isObject()) {
        r.message = QStringLiteral("AI 词条 JSON 解析失败：%1").arg(parseErr.errorString());
        return r;
    }
    const QJsonObject o = doc.object();
    const QString aiWord = o.value(QStringLiteral("word")).toString().trimmed();
    if (!aiWord.isEmpty())
        r.word = aiWord;
    r.phonetic = o.value(QStringLiteral("phonetic")).toString().trimmed();
    r.meanings = jsonStringList(o.value(QStringLiteral("meanings")));
    r.example = o.value(QStringLiteral("example")).toString().trimmed();
    r.exampleZh = o.value(QStringLiteral("exampleZh")).toString().trimmed();
    r.collocations = jsonStringList(o.value(QStringLiteral("collocations")));
    r.forms = jsonStringList(o.value(QStringLiteral("forms")));
    r.aiNote = o.value(QStringLiteral("aiNote")).toString().trimmed();
    if (r.meanings.isEmpty()) {
        r.message = QStringLiteral("AI 返回的词条没有义项，已按未查到处理"
                                   "（可重试，或换一个模型）");
        return r;
    }
    r.source = DictResult::Source::Ai;
    r.found = true;
    r.message = QStringLiteral("AI 词典");
    return r;
}

// ---------------- DictionaryCard ----------------

DictionaryCard::DictionaryCard(const AppSettings* settings, VocabStore* store,
                               QWidget* parent)
    : QWidget(parent)
    , m_settings(settings)
    , m_store(store)
    , m_nam(new QNetworkAccessManager(this))
{
    setObjectName(QStringLiteral("vocabRoot"));
    setProperty("shellEmbedded", true); // 弹窗/嵌入时底色由外层给，卡片自带白底
    setStyleSheet(QString::fromUtf8(kVocabStyle));
    buildUi();
    clearCard();
}

DictionaryCard::~DictionaryCard()
{
    if (m_reply)
        m_reply->abort();
}

void DictionaryCard::setStore(VocabStore* store)
{
    m_store = store;
    setCollected(m_store && m_result.found && m_store->contains(m_result.word));
}

void DictionaryCard::buildUi()
{
    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    QFrame* card = vocabCard(this);
    outer->addWidget(card);
    auto* lay = new QVBoxLayout(card);
    lay->setContentsMargins(16, 16, 16, 16);
    lay->setSpacing(8);

    // 头部两行：第一行单词+音标+来源，第二行发音/收藏右对齐。
    // 单行挤排时按钮与长单词互相挤压截断，两行后各种长度都完整。
    auto* head = new QHBoxLayout;
    head->setSpacing(8);
    m_wordLabel = new QLabel(card);
    m_wordLabel->setObjectName(QStringLiteral("vocabWord"));
    m_wordLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_wordLabel->setWordWrap(true); // 超长单词换行而非截断
    m_wordLabel->setMinimumWidth(0);
    m_wordLabel->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    m_phoneticLabel = new QLabel(card);
    m_phoneticLabel->setObjectName(QStringLiteral("vocabPhonetic"));
    m_phoneticLabel->setWordWrap(true);
    m_sourceBadge = UiStyle::badge(QString(), card);
    head->addWidget(m_wordLabel, 1);
    head->addWidget(m_phoneticLabel);
    head->addWidget(m_sourceBadge);
    lay->addLayout(head);

    auto* actions = new QHBoxLayout;
    actions->setSpacing(8);
    m_speakBtn = UiStyle::ghostButton(QStringLiteral("发音"), card);
    m_speakBtn->setToolTip(QStringLiteral("朗读这个单词（系统语音合成）"));
    m_collectBtn = UiStyle::primaryButton(QStringLiteral("收藏到生词本"), card);
    // 按钮按文案实测设最小宽度，布局压缩时不截字
    for (QPushButton* b : {m_speakBtn, m_collectBtn}) {
        b->setMinimumWidth(b->fontMetrics().horizontalAdvance(b->text()) + 36);
        b->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    }
    actions->addStretch(1);
    actions->addWidget(m_speakBtn);
    actions->addWidget(m_collectBtn);
    lay->addLayout(actions);

    m_meaningsLabel = bodyLabel(QString(), card);
    m_exampleLabel = bodyLabel(QString(), card);
    m_collocLabel = bodyLabel(QString(), card);
    m_aiNoteLabel = bodyLabel(QString(), card);
    lay->addWidget(m_meaningsLabel);
    lay->addWidget(m_exampleLabel);
    lay->addWidget(m_collocLabel);
    lay->addWidget(m_aiNoteLabel);

    m_statusLabel = mutedLabel(QString(), card);
    lay->addWidget(m_statusLabel);

    connect(m_speakBtn, &QPushButton::clicked, this, [this] { speakCurrent(); });
    connect(m_collectBtn, &QPushButton::clicked, this, [this] {
        if (!m_result.found) {
            setStatus(QStringLiteral("还没有可收藏的词条：先查到释义再收藏。"), true);
            return;
        }
        const VocabEntry entry = m_result.toEntry(m_context);
        if (m_store) {
            QString err;
            if (!m_store->add(entry, &err)) {
                setStatus(QStringLiteral("收藏失败：%1").arg(err), true);
                emit statusMessage(err, true);
                return;
            }
            setCollected(true);
            setStatus(QStringLiteral("已收藏到生词本，今天即可在复习里看到它。"));
        }
        emit collectRequested(entry);
    });
}

void DictionaryCard::setStatus(const QString& text, bool isError)
{
    UiStyle::setStatus(m_statusLabel, text, isError);
}

bool DictionaryCard::isCollected() const
{
    if (m_store && m_result.found)
        return m_store->contains(m_result.word);
    return m_collected;
}

void DictionaryCard::setCollected(bool collected)
{
    m_collected = collected;
    m_collectBtn->setText(collected ? QStringLiteral("已收藏")
                                    : QStringLiteral("收藏到生词本"));
    m_collectBtn->setEnabled(m_result.found && !collected);
}

void DictionaryCard::clearCard()
{
    m_result = DictResult();
    m_context.clear();
    m_wordLabel->setText(QStringLiteral("查词"));
    m_phoneticLabel->clear();
    m_sourceBadge->hide();
    m_meaningsLabel->setText(
        QStringLiteral("划词或输入单词后，这里显示音标、释义、例句与 AI 讲解。"));
    m_exampleLabel->hide();
    m_collocLabel->hide();
    m_aiNoteLabel->hide();
    m_speakBtn->setEnabled(false);
    setCollected(false);
    setStatus(QString());
}

void DictionaryCard::renderResult()
{
    m_wordLabel->setText(m_result.word.isEmpty() ? QStringLiteral("查词")
                                                 : m_result.word);
    m_phoneticLabel->setText(m_result.phonetic);
    if (m_result.found) {
        m_sourceBadge->setText(m_result.source == DictResult::Source::Ai
                                   ? QStringLiteral("AI 词典")
                                   : QStringLiteral("本地词库"));
        m_sourceBadge->show();
        QStringList numbered;
        for (int i = 0; i < m_result.meanings.size(); ++i)
            numbered.append(QStringLiteral("%1. %2").arg(i + 1).arg(m_result.meanings.at(i)));
        m_meaningsLabel->setText(numbered.join(QLatin1Char('\n')));
    } else {
        m_sourceBadge->hide();
        m_meaningsLabel->setText(QStringLiteral("未查到释义。"));
    }
    QString example = m_result.example;
    if (!m_result.exampleZh.isEmpty())
        example += (example.isEmpty() ? QString() : QStringLiteral("\n"))
            + m_result.exampleZh;
    m_exampleLabel->setText(example.isEmpty()
                                ? QString()
                                : QStringLiteral("例句：%1").arg(example));
    m_exampleLabel->setVisible(!example.isEmpty());

    QStringList extra;
    if (!m_result.collocations.isEmpty())
        extra.append(QStringLiteral("搭配：%1")
                         .arg(m_result.collocations.join(QStringLiteral("；"))));
    if (!m_result.forms.isEmpty())
        extra.append(QStringLiteral("词形：%1")
                         .arg(m_result.forms.join(QStringLiteral("；"))));
    m_collocLabel->setText(extra.join(QLatin1Char('\n')));
    m_collocLabel->setVisible(!extra.isEmpty());

    m_aiNoteLabel->setText(m_result.aiNote.isEmpty()
                               ? QString()
                               : QStringLiteral("AI 讲解：%1").arg(m_result.aiNote));
    m_aiNoteLabel->setVisible(!m_result.aiNote.isEmpty());

    m_speakBtn->setEnabled(!m_result.word.isEmpty());
    setCollected(m_store && m_result.found && m_store->contains(m_result.word));
}

void DictionaryCard::showEntry(const VocabEntry& entry)
{
    ++m_seq; // 作废在途查词，避免旧结果盖掉手动展示的条目
    if (m_reply)
        m_reply->abort();
    DictResult r;
    r.word = entry.word;
    r.phonetic = entry.phonetic;
    r.meanings = entry.meanings;
    r.example = entry.example;
    r.exampleZh = entry.exampleZh;
    r.collocations = entry.collocations;
    r.forms = entry.forms;
    r.aiNote = entry.aiNote;
    r.found = entry.isValid() && !entry.meanings.isEmpty();
    r.source = DictResult::Source::Local;
    r.message = QStringLiteral("来自生词本");
    m_result = r;
    m_context = entry.context;
    renderResult();
    setStatus(r.message);
}

bool DictionaryCard::aiConfigured() const
{
    return m_settings && !m_settings->aiApiKey.trimmed().isEmpty()
        && !m_settings->aiModel.trimmed().isEmpty()
        && !m_settings->aiBaseUrl.trimmed().isEmpty();
}

void DictionaryCard::lookup(const QString& word, const QString& context)
{
    const QString w = word.trimmed();
    m_context = context.trimmed();
    const quint64 seq = ++m_seq;
    if (m_reply)
        m_reply->abort();
    if (w.isEmpty()) {
        DictResult r;
        r.message = QStringLiteral("没有要查的单词：先选中或输入一个词。");
        finishLookup(r);
        return;
    }
    m_result = DictResult();
    m_result.word = w;
    renderResult();
    if (aiConfigured()) {
        setStatus(QStringLiteral("正在用 AI 模型查「%1」…").arg(w));
        startAiLookup(w, seq);
        return;
    }
    // 未配 AI：本地词库降级；查不到就明说，不编造
    DictResult local = vocabLookupLocal(w);
    if (local.found) {
        finishLookup(local);
    } else {
        local.message = QStringLiteral(
            "本地词库（%1 个常用词）里没有「%2」，且尚未配置 AI 模型。"
            "在设置里填好 AI 协议/地址/密钥/模型后即可查任意单词的完整词条。")
                            .arg(vocabLocalDictSize())
                            .arg(w);
        finishLookup(local);
    }
}

void DictionaryCard::finishLookup(const DictResult& result)
{
    m_result = result;
    renderResult();
    setStatus(result.message, !result.found);
    emit lookupFinished(result.found, result.message);
}

void DictionaryCard::startAiLookup(const QString& word, quint64 seq)
{
    const AppSettings& s = *m_settings;
    // 复用 Translator 的三协议请求构造（URL/鉴权头/body 形状都由它负责），
    // 但其 system prompt 是「只输出译文」的翻译专用提示，直接用会让模型把
    // 查词指令当原文翻译。故构造后把 body 里的 system 字段替换为词典提示，
    // user 内容换成查词指令；协议差异只剩字段位置，下面的替换逐协议处理。
    const QString system = QStringLiteral(
        "你是英汉词典。只输出一个 JSON 对象，不要 Markdown 围栏，不要任何解释文字。"
        "字段：word（原词）、phonetic（英式音标，含斜杠）、meanings（义项数组，"
        "每项以词性开头如 \"n. …\"，最多 4 项）、example（一个地道英文例句）、"
        "exampleZh（例句中文译文）、collocations（常用搭配数组，最多 4 项）、"
        "forms（词形变化数组，如过去式/复数，无则空数组）、"
        "aiNote（一两句中文讲解：记忆法或易混辨析）。释义用简体中文。");
    QString user = QStringLiteral("查单词：%1").arg(word);
    if (!m_context.isEmpty())
        user += QStringLiteral("\n它在原句中的语境：%1\n请把该语境下的义项排在最前。")
                    .arg(m_context);

    Translator::AiHttpRequest req = Translator::buildAiTranslateRequest(
        s.aiProtocol, s.aiBaseUrl, s.aiApiKey, s.aiModel, user, QStringLiteral("zh"));
    if (!req.url.isValid() || req.body.isEmpty()) {
        DictResult local = vocabLookupLocal(word);
        if (!local.found)
            local.message = QStringLiteral(
                "AI 配置不可用（协议「%1」或接口地址有误），本地词库也没有「%2」。"
                "请在设置里检查 AI 协议（openai/anthropic/gemini）与接口地址。")
                                .arg(s.aiProtocol, word);
        else
            local.message += QStringLiteral("；AI 配置不可用，已降级本地词库。");
        finishLookup(local);
        return;
    }
    // 替换 system prompt（保持 Translator 构造的其余字段原样）
    QJsonDocument bodyDoc = QJsonDocument::fromJson(req.body);
    QJsonObject body = bodyDoc.object();
    const QString protocol = s.aiProtocol.trimmed().toLower();
    if (protocol == QLatin1String("anthropic")) {
        body.insert(QStringLiteral("system"), system);
    } else if (protocol == QLatin1String("gemini")) {
        body.insert(QStringLiteral("systemInstruction"),
                    QJsonObject{{QStringLiteral("parts"),
                                 QJsonArray{QJsonObject{
                                     {QStringLiteral("text"), system}}}}});
    } else { // openai 兼容：messages[0] 为 system
        QJsonArray messages = body.value(QStringLiteral("messages")).toArray();
        if (!messages.isEmpty()) {
            QJsonObject first = messages.at(0).toObject();
            first.insert(QStringLiteral("content"), system);
            messages.replace(0, first);
            body.insert(QStringLiteral("messages"), messages);
        }
    }
    req.body = QJsonDocument(body).toJson(QJsonDocument::Compact);

    // 代理与 Translator::setProxy 同口径：socks5/http 显式设置，
    // none/system 走默认（system 由主进程全局处理）。
    if (s.proxyMode == QLatin1String("socks5"))
        m_nam->setProxy(QNetworkProxy(QNetworkProxy::Socks5Proxy, s.proxyHost,
                                      quint16(s.proxyPort)));
    else if (s.proxyMode == QLatin1String("http"))
        m_nam->setProxy(QNetworkProxy(QNetworkProxy::HttpProxy, s.proxyHost,
                                      quint16(s.proxyPort)));
    else
        m_nam->setProxy(QNetworkProxy());

    QNetworkRequest httpReq(req.url);
    for (const auto& h : req.headers)
        httpReq.setRawHeader(h.first, h.second);
    QNetworkReply* reply = m_nam->post(httpReq, req.body);
    m_reply = reply;
    // 30 秒超时：词典卡不能无限转圈；超时按失败降级本地词库
    QTimer::singleShot(30000, reply, [reply] {
        if (reply->isRunning())
            reply->abort();
    });
    connect(reply, &QNetworkReply::finished, this, [this, reply, seq, word, protocol] {
        reply->deleteLater();
        if (seq != m_seq)
            return; // 已被更新的查词取代
        const QByteArray raw = reply->readAll();
        const int httpStatus =
            reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        QString failReason;
        DictResult result;
        if (reply->error() != QNetworkReply::NoError && raw.isEmpty()) {
            failReason = QStringLiteral("AI 查词请求失败：%1").arg(reply->errorString());
        } else {
            QString parseErr;
            const QString aiText = Translator::parseAiTranslation(protocol, raw, &parseErr);
            if (aiText.isEmpty()) {
                failReason = QStringLiteral("AI 查词失败（HTTP %1）：%2")
                                 .arg(httpStatus)
                                 .arg(parseErr);
            } else {
                result = vocabParseAiDict(aiText, word);
                if (!result.found)
                    failReason = result.message;
            }
        }
        if (result.found) {
            finishLookup(result);
            return;
        }
        // AI 失败降级本地词库，并把失败原因明说，不假装 AI 查到了
        DictResult local = vocabLookupLocal(word);
        if (local.found) {
            local.message += QStringLiteral("；%1，已降级本地词库。").arg(failReason);
            finishLookup(local);
        } else {
            local.message = QStringLiteral("%1；本地词库也没有「%2」。"
                                           "请检查 AI 配置/网络后重试。")
                                .arg(failReason, word);
            finishLookup(local);
        }
    });
}

bool DictionaryCard::speakCurrent()
{
    QString err;
    if (speakText(m_result.word, &err)) {
        setStatus(QStringLiteral("正在朗读「%1」。").arg(m_result.word));
        return true;
    }
    setStatus(err, true);
    emit statusMessage(err, true);
    return false;
}

bool DictionaryCard::speakText(const QString& text, QString* error)
{
    const QString word = text.trimmed();
    if (word.isEmpty()) {
        if (error)
            *error = QStringLiteral("没有可朗读的单词。");
        return false;
    }
    // QtSpeech 未随当前 Qt 安装提供（无 QtTextToSpeech 组件），故走平台命令；
    // 集成方若日后打包 QtSpeech，可在此优先接 QTextToSpeech。
    QString program;
    QStringList args;
#if defined(Q_OS_MACOS)
    program = QStandardPaths::findExecutable(QStringLiteral("say"));
    args = {QStringLiteral("-v"), QStringLiteral("Samantha"), word};
#elif defined(Q_OS_WIN)
    program = QStandardPaths::findExecutable(QStringLiteral("powershell"));
    if (program.isEmpty())
        program = QStandardPaths::findExecutable(QStringLiteral("powershell.exe"));
    QString escaped = word;
    escaped.replace(QLatin1Char('\''), QStringLiteral("''")); // PowerShell 单引号转义
    args = {QStringLiteral("-NoProfile"), QStringLiteral("-Command"),
            QStringLiteral("Add-Type -AssemblyName System.Speech; "
                           "(New-Object System.Speech.Synthesis.SpeechSynthesizer)"
                           ".Speak('%1')")
                .arg(escaped)};
#else
    for (const QString& cand : {QStringLiteral("espeak-ng"), QStringLiteral("espeak"),
                                QStringLiteral("spd-say")}) {
        program = QStandardPaths::findExecutable(cand);
        if (!program.isEmpty()) {
            args = cand == QLatin1String("spd-say")
                ? QStringList{word}
                : QStringList{QStringLiteral("-v"), QStringLiteral("en"), word};
            break;
        }
    }
#endif
    if (program.isEmpty()) {
        if (error)
            *error = QStringLiteral(
                "发音不可用：本机没有可用的语音合成（QtSpeech 未打包，"
                "平台 TTS 命令也未找到）。macOS 用 say、Windows 用 PowerShell SAPI、"
                "Linux 请安装 espeak-ng 后重试。");
        return false;
    }
    if (!QProcess::startDetached(program, args)) {
        if (error)
            *error = QStringLiteral("发音启动失败：%1 未能运行。").arg(program);
        return false;
    }
    return true;
}

// ---------------- VocabPanel ----------------

VocabPanel::VocabPanel(VocabStore* store, const AppSettings* settings, QWidget* parent)
    : QWidget(parent)
    , m_store(store)
    , m_settings(settings)
{
    setObjectName(QStringLiteral("vocabRoot"));
    setProperty("shellEmbedded", true);
    setStyleSheet(QString::fromUtf8(kVocabStyle));
    buildUi();
    if (m_store)
        connect(m_store, &VocabStore::changed, this, &VocabPanel::refresh);
    refresh();
}

void VocabPanel::buildUi()
{
    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(16, 8, 16, 16);
    outer->setSpacing(12);

    m_statsLabel = UiStyle::section(QString(), this);
    outer->addWidget(m_statsLabel);

    // ---- 生词列表区 ----
    QFrame* listCard = vocabCard(this);
    outer->addWidget(listCard, 1);
    auto* listLay = new QVBoxLayout(listCard);
    listLay->setContentsMargins(16, 12, 16, 16);
    listLay->setSpacing(8);
    auto* searchRow = new QHBoxLayout;
    searchRow->setSpacing(8);
    m_searchEdit = new QLineEdit(listCard);
    m_searchEdit->setPlaceholderText(QStringLiteral("搜索单词 / 释义 / 原句"));
    m_searchEdit->setClearButtonEnabled(true);
    auto* deleteBtn = UiStyle::ghostButton(QStringLiteral("删除所选"), listCard);
    auto* csvBtn = UiStyle::ghostButton(QStringLiteral("导出 CSV"), listCard);
    auto* ankiBtn = UiStyle::ghostButton(QStringLiteral("导出 Anki"), listCard);
    searchRow->addWidget(m_searchEdit, 1);
    searchRow->addWidget(deleteBtn);
    searchRow->addWidget(csvBtn);
    searchRow->addWidget(ankiBtn);
    listLay->addLayout(searchRow);
    m_list = new QListWidget(listCard);
    m_list->setAlternatingRowColors(false);
    listLay->addWidget(m_list, 1);
    listLay->addWidget(mutedLabel(
        QStringLiteral("双击一条生词可打开词典卡；删除不可撤销。"), listCard));

    // ---- 复习区 ----
    QFrame* reviewCard = vocabCard(this);
    outer->addWidget(reviewCard);
    auto* revLay = new QVBoxLayout(reviewCard);
    revLay->setContentsMargins(16, 12, 16, 16);
    revLay->setSpacing(8);
    auto* revHead = new QHBoxLayout;
    revHead->setSpacing(8);
    revHead->addWidget(UiStyle::section(QStringLiteral("生词复习"), reviewCard));
    m_modeCombo = new QComboBox(reviewCard);
    m_modeCombo->addItem(QStringLiteral("翻卡（遮释义）"),
                         int(ReviewMode::Flip));
    m_modeCombo->addItem(QStringLiteral("拼写测验"), int(ReviewMode::Spelling));
    m_modeCombo->addItem(QStringLiteral("选择题"), int(ReviewMode::Choice));
    auto* startBtn = UiStyle::primaryButton(QStringLiteral("开始今日复习"), reviewCard);
    m_progressLabel = mutedLabel(QString(), reviewCard);
    revHead->addWidget(m_modeCombo);
    revHead->addWidget(startBtn);
    revHead->addStretch(1);
    revHead->addWidget(m_progressLabel);
    revLay->addLayout(revHead);

    m_cardWordLabel = new QLabel(reviewCard);
    m_cardWordLabel->setObjectName(QStringLiteral("vocabWord"));
    m_cardWordLabel->setWordWrap(true);
    m_cardHintLabel = bodyLabel(QString(), reviewCard);
    m_cardAnswerLabel = bodyLabel(QString(), reviewCard);
    revLay->addWidget(m_cardWordLabel);
    revLay->addWidget(m_cardHintLabel);
    revLay->addWidget(m_cardAnswerLabel);

    auto* spellRow = new QHBoxLayout;
    spellRow->setSpacing(8);
    m_spellingEdit = new QLineEdit(reviewCard);
    m_spellingEdit->setPlaceholderText(QStringLiteral("根据释义拼出这个单词"));
    m_checkBtn = UiStyle::primaryButton(QStringLiteral("检查拼写"), reviewCard);
    spellRow->addWidget(m_spellingEdit, 1);
    spellRow->addWidget(m_checkBtn);
    revLay->addLayout(spellRow);

    m_choiceBox = new QWidget(reviewCard);
    auto* choiceLay = new QVBoxLayout(m_choiceBox);
    choiceLay->setContentsMargins(0, 0, 0, 0);
    choiceLay->setSpacing(8);
    for (int i = 0; i < 4; ++i) {
        auto* b = new QPushButton(m_choiceBox);
        b->setObjectName(QStringLiteral("vocabChoice"));
        choiceLay->addWidget(b);
        m_choiceBtns.append(b);
        connect(b, &QPushButton::clicked, this, [this, i] { chooseOption(i); });
    }
    revLay->addWidget(m_choiceBox);

    auto* gradeRow = new QHBoxLayout;
    gradeRow->setSpacing(8);
    m_revealBtn = UiStyle::ghostButton(QStringLiteral("显示释义"), reviewCard);
    m_gradeBox = new QWidget(reviewCard);
    auto* gradeLay = new QHBoxLayout(m_gradeBox);
    gradeLay->setContentsMargins(0, 0, 0, 0);
    gradeLay->setSpacing(8);
    m_unknownBtn = UiStyle::ghostButton(QStringLiteral("不认识"), m_gradeBox);
    m_fuzzyBtn = UiStyle::ghostButton(QStringLiteral("模糊"), m_gradeBox);
    m_knowBtn = UiStyle::primaryButton(QStringLiteral("认识"), m_gradeBox);
    gradeLay->addWidget(m_unknownBtn);
    gradeLay->addWidget(m_fuzzyBtn);
    gradeLay->addWidget(m_knowBtn);
    gradeRow->addWidget(m_revealBtn);
    gradeRow->addStretch(1);
    gradeRow->addWidget(m_gradeBox);
    revLay->addLayout(gradeRow);

    m_statusLabel = mutedLabel(QString(), this);
    outer->addWidget(m_statusLabel);

    connect(m_searchEdit, &QLineEdit::textChanged, this,
            [this] { refreshList(); });
    connect(m_list, &QListWidget::itemDoubleClicked, this,
            [this](QListWidgetItem* item) {
                emit wordActivated(item->data(Qt::UserRole).toString());
            });
    connect(deleteBtn, &QPushButton::clicked, this, [this] {
        const QString word = selectedWord();
        if (word.isEmpty()) {
            setStatus(QStringLiteral("先在列表里选中要删除的生词。"), true);
            return;
        }
        QString err;
        if (m_store && m_store->remove(word, &err))
            setStatus(QStringLiteral("已删除「%1」。").arg(word));
        else
            setStatus(QStringLiteral("删除失败：%1").arg(err), true);
    });
    connect(csvBtn, &QPushButton::clicked, this, [this] { exportTo(false); });
    connect(ankiBtn, &QPushButton::clicked, this, [this] { exportTo(true); });
    connect(startBtn, &QPushButton::clicked, this, &VocabPanel::startReview);
    connect(m_revealBtn, &QPushButton::clicked, this, &VocabPanel::revealAnswer);
    connect(m_checkBtn, &QPushButton::clicked, this, &VocabPanel::checkSpelling);
    connect(m_spellingEdit, &QLineEdit::returnPressed, this,
            &VocabPanel::checkSpelling);
    connect(m_knowBtn, &QPushButton::clicked, this,
            [this] { gradeCurrent(VocabGrade::Know); });
    connect(m_fuzzyBtn, &QPushButton::clicked, this,
            [this] { gradeCurrent(VocabGrade::Fuzzy); });
    connect(m_unknownBtn, &QPushButton::clicked, this,
            [this] { gradeCurrent(VocabGrade::Unknown); });

    m_cardWordLabel->setText(QStringLiteral("点「开始今日复习」开始"));
    m_cardHintLabel->setText(
        QStringLiteral("到期词按 SM-2 间隔排期：认识拉长间隔，不认识明天再来。"));
    m_cardAnswerLabel->hide();
    m_spellingEdit->hide();
    m_checkBtn->hide();
    m_choiceBox->hide();
    m_revealBtn->hide();
    m_gradeBox->hide();
}

void VocabPanel::setStatus(const QString& text, bool isError)
{
    UiStyle::setStatus(m_statusLabel, text, isError);
    if (!text.isEmpty())
        emit statusMessage(text, isError);
}

void VocabPanel::refresh()
{
    refreshStats();
    refreshList();
    // 复习进行中不重置队列：评分触发 changed 时只刷新列表/统计，
    // 队列推进由 gradeCurrent 自己负责。
}

void VocabPanel::refreshStats()
{
    if (!m_store) {
        m_statsLabel->setText(QStringLiteral("生词本未初始化"));
        return;
    }
    m_statsLabel->setText(
        QStringLiteral("生词 %1 · 今日待复习 %2 · 今日已复习 %3 · 已掌握 %4 · 连续 %5 天")
            .arg(m_store->count())
            .arg(m_store->dueCount())
            .arg(m_store->todayReviewed())
            .arg(m_store->masteredCount())
            .arg(m_store->streakDays()));
}

void VocabPanel::refreshList()
{
    if (!m_store)
        return;
    const QString keep = selectedWord();
    m_list->clear();
    const QDate today = QDate::currentDate();
    for (const VocabEntry& e : m_store->search(m_searchEdit->text())) {
        QString due;
        if (e.dueDate <= today)
            due = QStringLiteral("今日到期");
        else
            due = QStringLiteral("%1 到期").arg(e.dueDate.toString(QStringLiteral("MM-dd")));
        auto* item = new QListWidgetItem(
            QStringLiteral("%1  %2 — %3 · 掌握 %4/5 · %5")
                .arg(e.word, e.phonetic, e.primaryMeaning())
                .arg(e.mastery)
                .arg(due),
            m_list);
        item->setData(Qt::UserRole, e.word);
        if (e.word == keep)
            m_list->setCurrentItem(item);
    }
    if (m_list->count() == 0) {
        auto* item = new QListWidgetItem(
            m_searchEdit->text().trimmed().isEmpty()
                ? QStringLiteral("生词本还是空的：划词查词后点「收藏到生词本」。")
                : QStringLiteral("没有匹配「%1」的生词。").arg(m_searchEdit->text().trimmed()),
            m_list);
        item->setFlags(Qt::NoItemFlags);
        item->setForeground(QColor(QStringLiteral("#9AA3B2")));
        item->setTextAlignment(Qt::AlignCenter);
        item->setSizeHint(QSize(0, 56));
    }
}

QString VocabPanel::selectedWord() const
{
    QListWidgetItem* item = m_list->currentItem();
    return item ? item->data(Qt::UserRole).toString() : QString();
}

void VocabPanel::exportTo(bool anki)
{
    if (!m_store || m_store->count() == 0) {
        setStatus(QStringLiteral("生词本为空，没有可导出的内容。"), true);
        return;
    }
    const QString suggested = anki ? QStringLiteral("snaptrans-vocab-anki.tsv")
                                   : QStringLiteral("snaptrans-vocab.csv");
    const QString filter = anki ? QStringLiteral("Anki TSV (*.tsv);;所有文件 (*)")
                                : QStringLiteral("CSV (*.csv);;所有文件 (*)");
    const QString path = QFileDialog::getSaveFileName(
        this, anki ? QStringLiteral("导出 Anki 词表") : QStringLiteral("导出 CSV"),
        suggested, filter);
    if (path.isEmpty())
        return;
    QString err;
    const bool ok = anki ? m_store->exportAnkiTsv(path, &err)
                         : m_store->exportCsv(path, &err);
    if (ok)
        setStatus(QStringLiteral("已导出 %1 条生词到 %2%3")
                      .arg(m_store->count())
                      .arg(path, anki ? QStringLiteral("（Anki 导入选 Tab 分隔、允许 HTML）")
                                      : QString()));
    else
        setStatus(QStringLiteral("导出失败：%1").arg(err), true);
}

void VocabPanel::startReview()
{
    if (!m_store || m_store->count() == 0) {
        setStatus(QStringLiteral("生词本为空：先收藏几个单词再来复习。"), true);
        return;
    }
    QList<VocabEntry> due = m_store->dueToday();
    if (due.isEmpty()) {
        // 无到期词时改用全部生词加练，但明说不是到期复习
        setStatus(QStringLiteral("今日没有到期词，已改用全部 %1 个生词加练"
                                 "（评分仍会更新排期）。")
                      .arg(m_store->count()));
        due = m_store->entries();
    }
    startReviewWith(due);
}

void VocabPanel::startReviewWith(const QList<VocabEntry>& entries)
{
    m_queue = entries;
    m_sessionTotal = entries.size();
    m_sessionDone = 0;
    m_sessionKnow = 0;
    m_requeuedWords.clear();
    if (m_queue.isEmpty()) {
        setStatus(QStringLiteral("没有可复习的生词。"), true);
        return;
    }
    showCurrentCard();
}

void VocabPanel::showCurrentCard()
{
    if (m_queue.isEmpty()) {
        endReview();
        return;
    }
    const VocabEntry& e = m_queue.first();
    const auto mode = ReviewMode(m_modeCombo->currentData().toInt());
    m_answerShown = false;
    m_progressLabel->setText(QStringLiteral("本轮 %1/%2")
                                 .arg(m_sessionDone + 1)
                                 .arg(m_sessionTotal));
    m_cardAnswerLabel->hide();
    m_gradeBox->hide();
    m_spellingEdit->hide();
    m_checkBtn->hide();
    m_choiceBox->hide();
    m_revealBtn->hide();

    if (mode == ReviewMode::Flip) {
        // 遮释义：只给单词+音标+原句语境，想不起来再翻卡
        m_cardWordLabel->setText(e.word);
        QString hint = e.phonetic;
        if (!e.context.isEmpty())
            hint += (hint.isEmpty() ? QString() : QStringLiteral("\n"))
                + QStringLiteral("原句：%1").arg(e.context);
        m_cardHintLabel->setText(hint.isEmpty()
                                     ? QStringLiteral("想想它的意思，再点「显示释义」。")
                                     : hint);
        m_revealBtn->show();
    } else if (mode == ReviewMode::Spelling) {
        m_cardWordLabel->setText(QStringLiteral("拼出这个单词"));
        QString hint = e.meanings.join(QStringLiteral("；"));
        if (!e.phonetic.isEmpty())
            hint += QStringLiteral("\n音标提示：%1").arg(e.phonetic);
        m_cardHintLabel->setText(hint);
        m_spellingEdit->clear();
        m_spellingEdit->show();
        m_checkBtn->show();
        m_spellingEdit->setFocus();
    } else { // Choice
        m_cardWordLabel->setText(e.word);
        m_cardHintLabel->setText(e.phonetic.isEmpty()
                                     ? QStringLiteral("选出正确释义：")
                                     : e.phonetic + QStringLiteral(" · 选出正确释义："));
        m_correctChoice = e.primaryMeaning();
        QStringList options{m_correctChoice};
        // 干扰项优先其他生词的主释义，不够时用本地词库释义补齐
        QList<VocabEntry> pool = m_store ? m_store->entries() : QList<VocabEntry>();
        std::shuffle(pool.begin(), pool.end(), *QRandomGenerator::global());
        for (const VocabEntry& other : pool) {
            if (options.size() >= 4)
                break;
            const QString m = other.primaryMeaning();
            if (!m.isEmpty() && !options.contains(m))
                options.append(m);
        }
        static const char* kFallback[] = {"n. 时间；次数", "v. 移动；搬家",
                                          "adj. 重要的", "n. 方法；方式"};
        for (const char* f : kFallback) {
            if (options.size() >= 4)
                break;
            if (!options.contains(QString::fromUtf8(f)))
                options.append(QString::fromUtf8(f));
        }
        std::shuffle(options.begin(), options.end(), *QRandomGenerator::global());
        for (int i = 0; i < m_choiceBtns.size(); ++i) {
            QPushButton* b = m_choiceBtns.at(i);
            b->setText(QStringLiteral("%1. %2").arg(QChar('A' + i)).arg(options.at(i)));
            b->setProperty("correct", false);
            b->setProperty("wrong", false);
            b->setEnabled(true);
            b->style()->unpolish(b);
            b->style()->polish(b);
        }
        m_choiceBox->show();
    }
}

void VocabPanel::revealAnswer()
{
    if (m_queue.isEmpty() || m_answerShown)
        return;
    const VocabEntry& e = m_queue.first();
    QStringList parts;
    parts.append(e.meanings.join(QStringLiteral("\n")));
    if (!e.example.isEmpty()) {
        QString ex = QStringLiteral("例句：%1").arg(e.example);
        if (!e.exampleZh.isEmpty())
            ex += QStringLiteral("\n%1").arg(e.exampleZh);
        parts.append(ex);
    }
    if (!e.collocations.isEmpty())
        parts.append(QStringLiteral("搭配：%1")
                         .arg(e.collocations.join(QStringLiteral("；"))));
    m_cardAnswerLabel->setText(parts.join(QStringLiteral("\n")));
    m_cardAnswerLabel->show();
    m_revealBtn->hide();
    m_answerShown = true;
    m_gradeBox->show(); // 看完释义再自评三档
}

void VocabPanel::checkSpelling()
{
    if (m_queue.isEmpty() || m_answerShown)
        return;
    const VocabEntry& e = m_queue.first();
    const QString input = m_spellingEdit->text().trimmed();
    const bool correct = input.compare(e.word, Qt::CaseInsensitive) == 0;
    m_cardAnswerLabel->setText(
        correct ? QStringLiteral("拼对了：%1 %2").arg(e.word, e.phonetic)
                : QStringLiteral("拼错了：你写的是「%1」，正确拼写是 %2 %3")
                      .arg(input.isEmpty() ? QStringLiteral("（空）") : input,
                           e.word, e.phonetic));
    m_cardAnswerLabel->show();
    m_checkBtn->hide();
    m_spellingEdit->setEnabled(false);
    m_answerShown = true;
    m_gradeBox->show();
    // 拼错时把焦点引导到「不认识/模糊」，但最终评分仍由用户点选
    (correct ? m_knowBtn : m_fuzzyBtn)->setFocus();
}

void VocabPanel::chooseOption(int index)
{
    if (m_queue.isEmpty() || m_answerShown || index < 0
        || index >= m_choiceBtns.size())
        return;
    const VocabEntry& e = m_queue.first();
    bool correct = false;
    for (QPushButton* b : m_choiceBtns) {
        const QString text = b->text().mid(3); // 去掉 "A. " 前缀
        if (text == m_correctChoice)
            b->setProperty("correct", true);
        b->setEnabled(false);
        b->style()->unpolish(b);
        b->style()->polish(b);
    }
    QPushButton* chosen = m_choiceBtns.at(index);
    correct = chosen->text().mid(3) == m_correctChoice;
    if (!correct) {
        chosen->setProperty("wrong", true);
        chosen->style()->unpolish(chosen);
        chosen->style()->polish(chosen);
    }
    m_cardAnswerLabel->setText(
        correct ? QStringLiteral("选对了。%1").arg(e.meanings.join(QStringLiteral("；")))
                : QStringLiteral("选错了，正确释义已标绿。%1")
                      .arg(e.meanings.join(QStringLiteral("；"))));
    m_cardAnswerLabel->show();
    m_answerShown = true;
    m_gradeBox->show();
    (correct ? m_knowBtn : m_fuzzyBtn)->setFocus();
}

void VocabPanel::gradeCurrent(VocabGrade g)
{
    if (m_queue.isEmpty() || !m_store)
        return;
    const VocabEntry current = m_queue.first();
    QString err;
    if (!m_store->grade(current.word, g, QDate::currentDate(), &err)) {
        setStatus(QStringLiteral("复习记录保存失败：%1").arg(err), true);
        return;
    }
    if (g == VocabGrade::Know)
        ++m_sessionKnow;
    m_queue.removeFirst();
    ++m_sessionDone;
    // 不认识的词本轮末尾再出现一次（只重排一次，避免死循环）；
    // SM-2 已把它排到明天，这里是会话内强化，不重复计进度分母。
    if (g == VocabGrade::Unknown
        && !m_requeuedWords.contains(current.word.toLower())) {
        m_requeuedWords.insert(current.word.toLower());
        VocabEntry again = m_store->find(current.word);
        if (again.isValid())
            m_queue.append(again);
    }
    m_spellingEdit->setEnabled(true);
    if (m_queue.isEmpty())
        endReview();
    else
        showCurrentCard();
}

void VocabPanel::endReview()
{
    m_progressLabel->clear();
    m_cardWordLabel->setText(QStringLiteral("本轮复习完成"));
    m_cardHintLabel->setText(
        QStringLiteral("共复习 %1 个词，其中认识 %2 个。今日待复习还剩 %3 个。")
            .arg(m_sessionDone)
            .arg(m_sessionKnow)
            .arg(m_store ? m_store->dueCount() : 0));
    m_cardAnswerLabel->hide();
    m_spellingEdit->hide();
    m_checkBtn->hide();
    m_choiceBox->hide();
    m_revealBtn->hide();
    m_gradeBox->hide();
    emit reviewFinished(m_sessionDone, m_sessionKnow);
}


// ============================================================ 划词查词入口
namespace {

// 从选区/光标处取词：优先选区文本（去首尾标点空白），无选区取光标下单词。
QString wordFromCursor(QPlainTextEdit* edit, const QPoint& viewportPos)
{
    QTextCursor cursor = edit->textCursor();
    QString word = cursor.selectedText().trimmed();
    if (word.isEmpty() || !viewportPos.isNull()) {
        QTextCursor at = viewportPos.isNull() ? cursor
                                              : edit->cursorForPosition(viewportPos);
        if (word.isEmpty() || !at.hasSelection()) {
            at.select(QTextCursor::WordUnderCursor);
            if (!at.selectedText().trimmed().isEmpty())
                word = at.selectedText().trimmed();
        }
    }
    // 去掉首尾标点（保留词内连字符/撇号）
    while (!word.isEmpty() && !word.front().isLetterOrNumber())
        word.remove(0, 1);
    while (!word.isEmpty() && !word.back().isLetterOrNumber())
        word.chop(1);
    return word.left(40);
}

QString contextFromCursor(QPlainTextEdit* edit, const QPoint& viewportPos)
{
    const QTextCursor cursor = viewportPos.isNull()
                                   ? edit->textCursor()
                                   : edit->cursorForPosition(viewportPos);
    return cursor.block().text().trimmed().left(300);
}

class DictLookupFilter : public QObject
{
public:
    DictLookupFilter(QPlainTextEdit* edit, const AppSettings* settings,
                     VocabStore* store)
        : QObject(edit), m_edit(edit), m_settings(settings), m_store(store)
    {
    }

protected:
    bool eventFilter(QObject* watched, QEvent* event) override
    {
        if (watched == m_edit->viewport()
            && event->type() == QEvent::MouseButtonDblClick) {
            auto* me = static_cast<QMouseEvent*>(event);
            if (me->button() == Qt::LeftButton) {
                const QString word = wordFromCursor(m_edit, me->pos());
                if (word.size() >= 2) {
                    showDictionaryPopup(word, contextFromCursor(m_edit, me->pos()),
                                        m_settings, m_store, me->globalPosition().toPoint());
                    return true; // 双击查词，不再走默认选词
                }
            }
        }
        return QObject::eventFilter(watched, event);
    }

private:
    QPlainTextEdit* m_edit;
    const AppSettings* m_settings;
    VocabStore* m_store;
};

} // namespace

QWidget* showDictionaryPopup(const QString& word, const QString& context,
                             const AppSettings* settings, VocabStore* store,
                             const QPoint& atGlobal)
{
    const QString w = word.trimmed();
    if (w.isEmpty())
        return nullptr;
    auto* popup = new QWidget(nullptr, Qt::Tool | Qt::FramelessWindowHint
                                           | Qt::WindowStaysOnTopHint);
    popup->setAttribute(Qt::WA_DeleteOnClose);
    popup->setAttribute(Qt::WA_TranslucentBackground); // 弹窗圆角 20 外露
    popup->setObjectName(QStringLiteral("vocabRoot"));
    popup->setProperty("popup", true);
    popup->setStyleSheet(QString::fromUtf8(kVocabStyle));
    auto* lay = new QVBoxLayout(popup);
    lay->setContentsMargins(16, 12, 16, 16);
    lay->setSpacing(8);
    auto* head = new QHBoxLayout;
    head->setSpacing(8);
    head->addWidget(UiStyle::section(QStringLiteral("查词"), popup));
    head->addStretch(1);
    auto* closeBtn = UiStyle::ghostButton(QStringLiteral("关闭"), popup);
    head->addWidget(closeBtn);
    lay->addLayout(head);
    auto* card = new DictionaryCard(settings, store, popup);
    lay->addWidget(card);
    const auto closePopup = [popup] {
        // B 动效退出 130ms 后关闭
        auto* eff = new QGraphicsOpacityEffect(popup);
        eff->setOpacity(1.0);
        popup->setGraphicsEffect(eff);
        auto* anim = new QPropertyAnimation(eff, "opacity", popup);
        anim->setDuration(130);
        anim->setStartValue(1.0);
        anim->setEndValue(0.0);
        anim->setEasingCurve(QEasingCurve::OutCubic);
        QObject::connect(anim, &QPropertyAnimation::finished, popup,
                         &QWidget::close);
        anim->start(QAbstractAnimation::DeleteWhenStopped);
    };
    QObject::connect(closeBtn, &QPushButton::clicked, popup, closePopup);
    auto* esc = new QShortcut(QKeySequence(Qt::Key_Escape), popup);
    QObject::connect(esc, &QShortcut::activated, popup, closePopup);

    popup->setMinimumWidth(420);
    popup->setMaximumWidth(560);
    popup->adjustSize();
    QPoint pos = atGlobal + QPoint(12, 12);
    if (QScreen* screen = QGuiApplication::screenAt(atGlobal)) {
        const QRect avail = screen->availableGeometry();
        pos.setX(qBound(avail.left(), pos.x(),
                        qMax(avail.left(), avail.right() - popup->width())));
        pos.setY(qBound(avail.top(), pos.y(),
                        qMax(avail.top(), avail.bottom() - popup->height())));
    }
    popup->move(pos);
    popup->show();
    popup->raise();
    popup->activateWindow();
    UiStyle::fadeInWidget(popup, 180); // B 动效进入 180
    card->lookup(w, context);
    return popup;
}

void installDictionaryLookup(QPlainTextEdit* edit, const AppSettings* settings,
                             VocabStore* store)
{
    if (!edit || edit->property("dictLookupInstalled").toBool())
        return;
    edit->setProperty("dictLookupInstalled", true);
    auto* filter = new DictLookupFilter(edit, settings, store);
    edit->viewport()->installEventFilter(filter);
    edit->setContextMenuPolicy(Qt::CustomContextMenu);
    QObject::connect(edit, &QPlainTextEdit::customContextMenuRequested, edit,
                     [edit, settings, store](const QPoint& pos) {
                         QMenu* menu = edit->createStandardContextMenu(pos);
                         menu->setAttribute(Qt::WA_DeleteOnClose);
                         const QString word = wordFromCursor(edit, pos);
                         if (!word.isEmpty()) {
                             auto* act = new QAction(
                                 QStringLiteral("查词：%1").arg(word.left(24)), menu);
                             QObject::connect(act, &QAction::triggered, edit,
                                              [edit, settings, store, word, pos] {
                                                  showDictionaryPopup(
                                                      word, contextFromCursor(edit, pos),
                                                      settings, store,
                                                      edit->viewport()->mapToGlobal(pos));
                                              });
                             menu->insertAction(menu->actions().value(0), act);
                             menu->insertSeparator(menu->actions().value(1));
                         }
                         menu->popup(edit->viewport()->mapToGlobal(pos));
                     });
}
