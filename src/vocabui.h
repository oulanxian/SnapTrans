#pragma once
#include "vocabstore.h"

#include <QPointer>
#include <QSet>
#include <QWidget>

class AppSettings;
class QLabel;
class QLineEdit;
class QListWidget;
class QNetworkAccessManager;
class QNetworkReply;
class QPushButton;
class QComboBox;
class QPlainTextEdit;

// 单词学习 UI（模块E）：DictionaryCard（词典卡）+ VocabPanel（生词本/复习）。
// 样式：浅蓝青素净卡片（#EDF5F7 底、白卡、#1488A6 强调），与精灵小窗一致；
// 控件优先用 UiStyle 工厂，局部 QSS 只补本模块的卡片/选项按钮。
//
// ================= 集成说明（划词 / 精灵 / 托盘） =================
// 1) CMake：SNAPTRANS_SOURCES 追加 src/vocabstore.cpp src/vocabui.cpp。
//    本模块只依赖既有 Qt6::Widgets/Network，不需要新增 Qt 组件；
//    QtSpeech 未在当前 Qt 安装中，TTS 走平台命令（见 DictionaryCard::speakCurrent）。
// 2) 全局单例式持有（建议 AppController）：
//        m_vocabStore = new VocabStore(QString(), this);
//        QString err; if (!m_vocabStore->load(&err)) 提示用户(err);
//        m_vocabPanel = new VocabPanel(m_vocabStore, &m_settings);
//    AppSettings 指针为借用：集成方保证其生命周期长于卡片/面板；
//    设置重载后调 DictionaryCard::setSettings() / VocabPanel::setSettings()
//    或直接保证指针指向的 AppSettings 已更新（查词时现读字段，无需刷新调用）。
// 3) 划词查词：取词后 card->lookup(word, 原句) 显示在浮窗/精灵小窗里；
//    收藏按钮发 collectRequested(entry)，集成方接：
//        connect(card, &DictionaryCard::collectRequested, this,
//                [this](const VocabEntry& e){ QString err;
//                    if (!m_vocabStore->add(e, &err)) 提示(err);
//                    else card->setCollected(true); });
//    也可把 store 直接传给 DictionaryCard 构造函数的第三参，卡片自行收藏
//    并回显状态（collectRequested 仍会发，集成方只做提示即可，勿重复 add）。
// 4) 托盘：菜单加「生词本（今日待复习 N）」，N = store->dueCount()，
//    connect(store, &VocabStore::changed, ...) 时刷新文案；点击打开
//    VocabPanel 所在窗口并调 panel->startReview() 可直接进复习。
// 5) 精灵：小窗加一页放 DictionaryCard 或 VocabPanel 均可；两者都是普通
//    QWidget，不自带窗口标志，放进浮窗时由集成方设 Qt::Tool 等标志。
// =================================================================

// 一次查词结果。found=false 表示没查到（本地词库无此词且 AI 不可用/失败），
// message 说明原因与下一步（配 AI / 检查网络），UI 原样展示，绝不编造释义。
struct DictResult {
    QString word;
    QString phonetic;
    QStringList meanings;
    QString example;
    QString exampleZh;
    QStringList collocations;
    QStringList forms;
    QString aiNote;
    enum class Source { None, Ai, Local } source = Source::None;
    bool found = false;
    QString message; // 来源说明或失败原因（中文）
    VocabEntry toEntry(const QString& context = QString()) const;
};

// 内置基础词库查询（约 220 个常用词，离线降级用）：命中 found=true、
// source=Local；未命中 found=false（message 为空，由调用方组织提示文案）。
DictResult vocabLookupLocal(const QString& word);
// 内置词库词条数（UI/测试展示用，证明降级词库真实存在）。
int vocabLocalDictSize();
// 解析 AI 返回的结构化 JSON（容忍 ```json 围栏与前后杂文，截取首个 {...}）；
// 解析失败/无义项时 found=false，message 给原因。纯函数，可单测。
DictResult vocabParseAiDict(const QString& aiText, const QString& word);

// 词典卡：单词/音标/义项/例句+译文/搭配词形/AI 讲解 + 收藏 + 发音。
// 查词策略：已配置 AI（aiApiKey 与 aiModel 均非空，不看 translator 引擎
// 选择——配了 AI 就用 AI 查词）→ AI 结构化 JSON；未配置或 AI 失败 →
// 内置基础词库；两者都无 → 明说没查到并提示配 AI，不假装查到。
class DictionaryCard : public QWidget
{
    Q_OBJECT
public:
    // settings 可为 nullptr（纯本地词库模式）；store 可为 nullptr
    // （只发 collectRequested，由集成方收藏）。
    explicit DictionaryCard(const AppSettings* settings = nullptr,
                            VocabStore* store = nullptr,
                            QWidget* parent = nullptr);
    ~DictionaryCard() override;

    void setSettings(const AppSettings* settings) { m_settings = settings; }
    void setStore(VocabStore* store);

    // 查词（异步）：context 为划词原句，收藏时一并存入。新查词中止旧请求。
    void lookup(const QString& word, const QString& context = QString());
    // 直接展示一条已有生词（生词列表点开时用，不联网）。
    void showEntry(const VocabEntry& entry);
    void clearCard();

    DictResult currentResult() const { return m_result; }
    bool isCollected() const;
    void setCollected(bool collected); // 刷新收藏按钮文案/状态

    // 发音：QtSpeech 不可用时走平台命令——macOS say、Windows PowerShell
    // SAPI、Linux espeak-ng/espeak/spd-say（按序找第一个存在的）。
    // 找不到任何 TTS 或启动失败时返回 false 并在卡片状态行明说原因，
    // 同时发 statusMessage，绝不静默装作已发音。
    bool speakCurrent();
    static bool speakText(const QString& text, QString* error = nullptr);

signals:
    // 用户点收藏：entry 已含 context（lookup 时传入的原句）。
    // 传了 store 时卡片已自行 add()，本信号仅作通知；没传 store 时
    // 集成方必须接本信号完成收藏，并回调 setCollected(true)。
    void collectRequested(const VocabEntry& entry);
    void lookupFinished(bool found, const QString& message);
    void statusMessage(const QString& text, bool isError);

private:
    void buildUi();
    void renderResult();
    void setStatus(const QString& text, bool isError = false);
    void finishLookup(const DictResult& result);
    void startAiLookup(const QString& word, quint64 seq);
    bool aiConfigured() const;

    const AppSettings* m_settings = nullptr;
    VocabStore* m_store = nullptr;
    DictResult m_result;
    QString m_context;
    bool m_collected = false;
    quint64 m_seq = 0;
    QNetworkAccessManager* m_nam = nullptr;
    QPointer<QNetworkReply> m_reply;

    QLabel* m_wordLabel = nullptr;
    QLabel* m_phoneticLabel = nullptr;
    QLabel* m_sourceBadge = nullptr;
    QLabel* m_meaningsLabel = nullptr;
    QLabel* m_exampleLabel = nullptr;
    QLabel* m_collocLabel = nullptr;
    QLabel* m_aiNoteLabel = nullptr;
    QLabel* m_statusLabel = nullptr;
    QPushButton* m_collectBtn = nullptr;
    QPushButton* m_speakBtn = nullptr;
};

// 生词本面板：统计行 + 生词列表/搜索/删除/导出 + 复习（翻卡遮释义、
// 拼写测验、选择题，三档评分接 SM-2）。store 必须非空且已 load()。
class VocabPanel : public QWidget
{
    Q_OBJECT
public:
    explicit VocabPanel(VocabStore* store, const AppSettings* settings = nullptr,
                        QWidget* parent = nullptr);

    void setSettings(const AppSettings* settings) { m_settings = settings; }
    void refresh(); // 刷新统计行与列表（store changed 时自动调，一般无需手动）

    // 开始一轮复习：优先今日到期词；无到期词时提示并询问式地改用全部生词
    // （状态行明说，不假装是到期复习）。托盘「今日复习」入口直接调本函数。
    void startReview();
    // 指定词表复习（集成方自定义入口用，如只复习某次划词收藏）。
    void startReviewWith(const QList<VocabEntry>& entries);

signals:
    void wordActivated(const QString& word); // 列表双击：集成方打开词典卡
    void reviewFinished(int reviewed, int knowCount); // 一轮复习结束
    void statusMessage(const QString& text, bool isError);

private:
    enum class ReviewMode { Flip, Spelling, Choice };

    void buildUi();
    void refreshStats();
    void refreshList();
    void setStatus(const QString& text, bool isError = false);
    QString selectedWord() const;
    void exportTo(bool anki);

    void showCurrentCard();
    void revealAnswer();
    void gradeCurrent(VocabGrade g);
    void checkSpelling();
    void chooseOption(int index);
    void endReview();

    VocabStore* m_store = nullptr;
    const AppSettings* m_settings = nullptr;

    QLabel* m_statsLabel = nullptr;
    QLineEdit* m_searchEdit = nullptr;
    QListWidget* m_list = nullptr;
    QLabel* m_statusLabel = nullptr;

    QComboBox* m_modeCombo = nullptr;
    QLabel* m_progressLabel = nullptr;
    QLabel* m_cardWordLabel = nullptr;
    QLabel* m_cardHintLabel = nullptr;   // 音标/释义/例句（按模式遮罩）
    QLabel* m_cardAnswerLabel = nullptr; // 翻卡后/答题后展示的完整答案
    QLineEdit* m_spellingEdit = nullptr;
    QWidget* m_choiceBox = nullptr;
    QList<QPushButton*> m_choiceBtns;
    QPushButton* m_revealBtn = nullptr;
    QPushButton* m_checkBtn = nullptr;
    QWidget* m_gradeBox = nullptr;
    QPushButton* m_knowBtn = nullptr;
    QPushButton* m_fuzzyBtn = nullptr;
    QPushButton* m_unknownBtn = nullptr;

    QList<VocabEntry> m_queue;      // 本轮待复习（评分后弹出队首）
    int m_sessionTotal = 0;         // 本轮初始词数（进度分母，不含重排）
    int m_sessionDone = 0;
    int m_sessionKnow = 0;
    bool m_answerShown = false;
    QSet<QString> m_requeuedWords; // 本轮已因不认识重排过的词（每词只重排一次）
    QString m_correctChoice;        // 选择题正确释义文本
};

// 划词查词浮窗：在 atGlobal 附近弹出 DictionaryCard（工具窗，Esc/关闭按钮
// 关闭，收藏直接进 store）。返回浮窗指针（WA_DeleteOnClose，勿 delete）。
QWidget* showDictionaryPopup(const QString& word, const QString& context,
                             const AppSettings* settings, VocabStore* store,
                             const QPoint& atGlobal);

// 给文本区装划词查词入口：右键菜单顶部「查词：xxx」+ 双击单词弹词典卡。
// 重复调用同一 edit 无副作用。settings/store 指针须长于 edit（总控持有）。
void installDictionaryLookup(QPlainTextEdit* edit, const AppSettings* settings,
                             VocabStore* store);
