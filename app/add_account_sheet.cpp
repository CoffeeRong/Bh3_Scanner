#include "add_account_sheet.hpp"

#include "add_account_bili_page.hpp"
#include "add_account_official_page.hpp"

#include <QButtonGroup>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QStackedWidget>
#include <QVBoxLayout>

#include <algorithm>

AddAccountSheet::AddAccountSheet(std::shared_ptr<scanner::mihoyo::Client> official,
                                 std::shared_ptr<scanner::bilibili::Client> bili,
                                 const std::string& dataDir, QWidget* parent)
    : QDialog(parent) {
    setWindowTitle(QStringLiteral("添加账号"));
    setModal(true);
    setMinimumWidth(560);
    buildUi(bili, dataDir);
    officialPage_ = new AddAccountPage(official, pages_);
    pages_->insertWidget(0, officialPage_);
    connect(officialPage_, &AddAccountPage::completed, this, &AddAccountSheet::onPageCompleted);
    connect(officialPage_, &AddAccountPage::cancelled, this, [this] {
        if (officialPage_) officialPage_->deactivate(); // 停掉取码轮询
        reject();
    });
    switchTo(0);
}

void AddAccountSheet::buildUi(std::shared_ptr<scanner::bilibili::Client> bili,
                              const std::string& dataDir) {
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(28, 20, 28, 22);
    root->setSpacing(14);

    // 顶部标签：两个互斥的 checkable 按钮，点击切换右侧内容页。
    auto* tabRow = new QHBoxLayout();
    tabRow->setSpacing(4);
    officialTab_ = new QPushButton(QStringLiteral("官服"), this);
    biliTab_ = new QPushButton(QStringLiteral("B服"), this);
    for (QPushButton* tab : {officialTab_, biliTab_}) {
        tab->setObjectName(QStringLiteral("TabButton"));
        tab->setCheckable(true);
        tab->setCursor(Qt::PointingHandCursor);
        tabRow->addWidget(tab);
    }
    tabRow->addStretch();
    root->addLayout(tabRow);

    auto* divider = new QFrame(this);
    divider->setFrameShape(QFrame::HLine);
    divider->setStyleSheet(QStringLiteral("color:#e3e9f3;"));
    root->addWidget(divider);

    pages_ = new QStackedWidget(this);
    // B 服页先建（需要 dataDir 注入 WebView2 配置目录）；官服页在构造尾部插入。
    biliPage_ = new AddBiliAccountPage(bili, dataDir, pages_);
    pages_->addWidget(biliPage_);
    root->addWidget(pages_, 1);

    connect(biliPage_, &AddBiliAccountPage::completed, this, &AddAccountSheet::onPageCompleted);
    connect(biliPage_, &AddBiliAccountPage::cancelled, this, [this] {
        if (biliPage_) biliPage_->deactivate(); // 关闭验证服务、唤醒等待中的 worker
        reject();
    });
    connect(biliPage_, &AddBiliAccountPage::preferredSizeChanged, this, [this] {
        // 验证区不再可见 → 允许缩回；否则只增不减。
        const bool shrink = !(biliPage_ && biliPage_->captchaVisible());
        adjustToPage(shrink);
    });
    connect(officialTab_, &QPushButton::clicked, this, [this] { switchTo(0); });
    connect(biliTab_, &QPushButton::clicked, this, [this] { switchTo(1); });
}

void AddAccountSheet::switchTo(int index) {
    if (!pages_) return;
    if (current_ != index) {
        // 离开当前页：取消其在途会话（官服页停止轮询、B 服页关闭验证服务）。
        if (current_ == 0 && officialPage_) officialPage_->deactivate();
        if (current_ == 1 && biliPage_) biliPage_->deactivate();
    }
    current_ = index;
    officialTab_->setChecked(index == 0);
    biliTab_->setChecked(index == 1);
    pages_->setCurrentIndex(index);
    if (index == 0 && officialPage_) officialPage_->activate();
    if (index == 1 && biliPage_) biliPage_->activate();
    adjustToPage();
}

void AddAccountSheet::adjustToPage(bool allowShrink) {
    if (allowShrink) {
        // 验证区收起：回到单栏宽度。这里不依赖 sizeHint——子控件刚 hide 时布局
        // 的缓存尺寸还没刷新，取到的仍是带验证区的宽度（实测窗口收不回来）。
        // 620 = 左表单最小宽度 430/470 + 对话框左右边距 + 余量，够放二维码。
        const int height = std::max(sizeHint().height(), 460);
        resize(620, height);
        return;
    }
    // 换页/展开：只增不减，避免来回跳动。
    const QSize hint = sizeHint();
    resize(std::max(width(), hint.width()), std::max(height(), hint.height()));
}

void AddAccountSheet::onPageCompleted() {
    if (current_ == 0 && officialPage_) account_ = officialPage_->account();
    if (current_ == 1 && biliPage_) account_ = biliPage_->account();
    if (!account_) return;
    accept();
}
