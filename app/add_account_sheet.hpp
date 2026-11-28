#pragma once
#include "account/model.hpp"
#include "bilibili/client.hpp"
#include "mihoyo/client.hpp"

#include <QDialog>

#include <memory>
#include <optional>
#include <string>

class AddAccountPage;
class AddBiliAccountPage;
class QPushButton;
class QStackedWidget;

// 添加账号对话框：顶部「官服 / B服」两个标签切换，下面是对应渠道的添加页。
// 取代原先"先弹渠道选择、再弹对应对话框"的两段式交互。
class AddAccountSheet final : public QDialog {
    Q_OBJECT
public:
    AddAccountSheet(std::shared_ptr<scanner::mihoyo::Client> official,
                    std::shared_ptr<scanner::bilibili::Client> bili,
                    const std::string& dataDir, QWidget* parent = nullptr);

    std::optional<scanner::account::Account> account() const { return account_; }

private:
    void buildUi(std::shared_ptr<scanner::bilibili::Client> bili, const std::string& dataDir);
    void switchTo(int index);
    void onPageCompleted();
    // allowShrink：验证区收起时允许窗口缩回（否则只增不减，关掉验证后留一大片空白）。
    void adjustToPage(bool allowShrink = false);

    QStackedWidget* pages_ = nullptr;
    QPushButton* officialTab_ = nullptr;
    QPushButton* biliTab_ = nullptr;
    AddAccountPage* officialPage_ = nullptr;
    AddBiliAccountPage* biliPage_ = nullptr;
    std::optional<scanner::account::Account> account_;
    int current_ = 0;
};
