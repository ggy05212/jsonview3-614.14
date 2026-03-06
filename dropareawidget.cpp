#include "dropareawidget.h"
#include <QHBoxLayout>
#include <QVBoxLayout>
#include <QLabel>
#include <QMimeData>
#include <QDataStream>
#include <QMessageBox>
#include <QKeyEvent>
#include <QFrame>
#include <QApplication>
#include <QFileDialog>
#include <QMenu>
#include <QAction>
#include <QDebug>

// 匿名命名空间：内部工具函数/类，仅当前文件可见，外部无法访问
namespace
{
    /**
     * @brief 从数据流中递归读取节点路径，并创建对应的树形节点
     * @param ds 已绑定拖放数据的数据流
     * @return 创建好的树节点 QTreeWidgetItem*
     */
    static QTreeWidgetItem* readPathItem(QDataStream& ds)
    {
        QString path;   // 节点完整路径（如 data/GCU_Voltage）
        int cnt;        // 子节点数量
        ds >> path >> cnt;

        auto item = new QTreeWidgetItem;
        // 取路径最后一段作为节点显示名称
        QString name = path.split('/').last();
        item->setText(0, name);    // 第0列：节点名称
        item->setText(1, "");      // 第1列：节点值（初始为空）

        // 递归创建所有子节点
        for (int i = 0; i < cnt; ++i)
        {
            item->addChild(readPathItem(ds));
        }
        return item;
    }

    /**
     * @brief 自定义Tree控件：仅允许接收拖入，不允许向外拖动
     */
    class DropTree : public QTreeWidget
    {
    public:
        explicit DropTree(QWidget* p = nullptr) : QTreeWidget(p)
        {
            setAcceptDrops(true);                   // 允许接收拖放
            setDropIndicatorShown(true);            // 显示拖放位置指示线
            setDragDropMode(QAbstractItemView::DropOnly); // 仅接收拖入，禁止拖动
        }

    protected:
        // 接收拖放数据的核心重载函数
        bool dropMimeData(QTreeWidgetItem* parent, int idx, const QMimeData* data, Qt::DropAction action) override;
        // 返回当前控件支持的拖放数据MIME类型
        QStringList mimeTypes() const override;
    };

    /**
     * @brief 接收拖放数据，解析并创建树节点
     */
    bool DropTree::dropMimeData(QTreeWidgetItem* parent, int idx, const QMimeData* data, Qt::DropAction action)
    {
        Q_UNUSED(action);
        // 只接收自定义的tree节点数据格式，过滤其他拖放内容
        if (!data->hasFormat("application/x-treewidget-items"))
            return false;

        // 读取自定义二进制数据流
        QByteArray ba = data->data("application/x-treewidget-items");
        QDataStream ds(ba);
        quint8 ver;
        ds >> ver;          // 读取版本号（可用于后续兼容扩展）
        int count;
        ds >> count;        // 读取拖放节点数量

        QStringList texts;
        int pos = idx;

        // 循环创建所有拖入节点
        for (int i = 0; i < count; ++i)
        {
            auto item = readPathItem(ds);
            texts << item->text(0);

            // 插入到对应父节点下 或 顶层
            if (parent)
                parent->insertChild(pos++, item);
            else
                insertTopLevelItem(pos++, item);
        }

        // 通知父Widget保存操作记录，用于撤销（Ctrl+Z）
        auto owner = qobject_cast<DropAreaWidget*>(parentWidget());
        if (owner)
        {
            owner->saveDropState(texts, parent, idx);
        }

        return true;
    }

    /**
     * @brief 声明支持的自定义MIME数据类型
     */
    QStringList DropTree::mimeTypes() const
    {
        return {"application/x-treewidget-items"};
    }

} // namespace

// ============================================================
// 构造函数：创建整个界面（左侧树 + 右侧值编辑区 + 功能按钮）
// ============================================================
DropAreaWidget::DropAreaWidget(QWidget *parent) : QWidget(parent)
{
    // 设置控件样式：虚线边框 + 浅灰色背景
    setStyleSheet(R"(
        DropAreaWidget { border:2px dashed #666; background:#f8f8f8; }
    )");

    // 主布局：左右结构（左侧树7份，右侧编辑区3份）
    QHBoxLayout* mainLayout = new QHBoxLayout(this);
    mainLayout->setContentsMargins(20,20,20,20);  // 边距
    mainLayout->setSpacing(15);                  // 控件间距

    // ====================== 左侧：拖放树区域 ======================
    QVBoxLayout* dropLayout = new QVBoxLayout;
    dropLayout->addWidget(new QLabel("拖放区域（节点 | 值）", this));

    // 创建自定义只接收拖放的树
    m_tree = new DropTree(this);
    m_tree->setColumnCount(2);                 // 固定两列：节点名、值
    m_tree->setHeaderLabels({"节点","值"});     // 表头
    // 支持Ctrl/Shift多选节点
    m_tree->setSelectionMode(QAbstractItemView::ExtendedSelection);

    dropLayout->addWidget(m_tree);
    mainLayout->addLayout(dropLayout,7);        // 左侧占7份比例

    // ====================== 右侧：值编辑面板 ======================
    QVBoxLayout* valueLayout = new QVBoxLayout;
    valueLayout->addWidget(new QLabel("<b>节点值设置</b>", this));

    // 水平分隔线
    QFrame* line = new QFrame;
    line->setFrameShape(QFrame::HLine);
    valueLayout->addWidget(line);

    // 当前选中节点名称显示
    valueLayout->addWidget(new QLabel("当前节点：", this));
    m_nodeNameLabel = new QLabel("未选中节点", this);
    valueLayout->addWidget(m_nodeNameLabel);

    // 值输入框
    valueLayout->addWidget(new QLabel("设置值：", this));
    m_valueEdit = new QLineEdit(this);
    valueLayout->addWidget(m_valueEdit);

    // 功能按钮
    m_saveBtn = new QPushButton("保存值", this);
    valueLayout->addWidget(m_saveBtn);

    m_exportBtn = new QPushButton("导出 JSON", this);
    valueLayout->addWidget(m_exportBtn);

    valueLayout->addStretch(); // 弹性占位，把控件顶到上方
    mainLayout->addLayout(valueLayout,3); // 右侧占3份比例

    // ====================== 右键菜单：删除节点 ======================
    m_menu = new QMenu(this);
    QAction* del = new QAction("删除节点", this);
    connect(del, &QAction::triggered, this, &DropAreaWidget::deleteSelectedNode);
    m_menu->addAction(del);

    // 右键菜单触发：在树控件上点击右键弹出
    m_tree->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_tree, &QTreeWidget::customContextMenuRequested, [this](QPoint p) {
        // 获取右键点击位置的节点
        auto item = m_tree->itemAt(p);
        if (!item) return;

        // 设置为当前节点，并同步到右侧编辑区
        m_tree->setCurrentItem(item);
        m_nodeNameLabel->setText(item->text(0));
        m_valueEdit->setText(item->text(1));

        // 在鼠标位置弹出菜单
        m_menu->exec(m_tree->mapToGlobal(p));
    });

    // ====================== 树节点点击事件 ======================
    connect(m_tree, &QTreeWidget::itemClicked, [this](QTreeWidgetItem* item) {
        if (!item) return;
        // 点击节点时，把节点名和值显示到右侧编辑区
        m_nodeNameLabel->setText(item->text(0));
        m_valueEdit->setText(item->text(1));
    });

    // ====================== 按钮信号绑定 ======================
    connect(m_saveBtn, &QPushButton::clicked, this, &DropAreaWidget::saveNodeValue);
    connect(m_exportBtn, &QPushButton::clicked, this, &DropAreaWidget::exportJson);

    // ====================== 全局撤销（Ctrl+Z）监听 ======================
    qApp->installEventFilter(this);
}

// ============================================================
// 事件过滤器：全局监听键盘事件，实现Ctrl+Z撤销
// ============================================================
bool DropAreaWidget::eventFilter(QObject* w, QEvent* e)
{
    if (e->type() == QEvent::KeyPress)
    {
        QKeyEvent* ke = static_cast<QKeyEvent*>(e);
        // 判断是否是撤销快捷键（Ctrl+Z）
        if (ke->matches(QKeySequence::Undo))
        {
            undoLastAction();  // 执行撤销
            return true;       // 事件已处理，不再传递
        }
    }
    return QWidget::eventFilter(w,e);
}

// ============================================================
// 保存节点值：将右侧输入框的值保存到树节点 + DataManager
// ============================================================
void DropAreaWidget::saveNodeValue()
{
    // 1. 获取当前选中节点
    auto item = m_tree->currentItem();
    if (!item)
    {
        QMessageBox::warning(this,"提示","请先选中节点！");
        return;
    }

    // 2. 获取新旧值，若相同则不处理
    QString oldVal = item->text(1);
    QString newVal = m_valueEdit->text().trimmed();
    if (oldVal == newVal) return;

    // 3. 获取节点唯一路径（用于定位JSON数据）
    QString path = getItemPath(item);

    // 4. 核心：更新数据管理器（同步到JSON结构）
    updateDataManagerByPath(path, newVal);

    // 5. 记录操作，用于撤销
    saveEditState(item, oldVal, newVal);

    // 6. 更新界面显示
    item->setText(1, newVal);
}

// ============================================================
// 核心函数：根据节点路径，把值写入 DataManager（JSON结构）
// 支持：data/byt/bit/Message 全层级自动匹配
// ============================================================
void DropAreaWidget::updateDataManagerByPath(const QString& path, const QString& value)
{
    auto& root = DataManager::instance()->getRoot();

    qDebug() << "\n==================================================";
    qDebug() << "【最终写入】path = " << path;
    qDebug() << " value = " << value;

    QString fullPath = path;

    // ----------------------
    // 自动补全路径：兼容不带 data/ 开头的路径
    // ----------------------
    if (!path.startsWith("data/") && path != "id" && path != "name") {
        fullPath = "data/" + path;
        qDebug() << " 自动补全路径 → " << fullPath;
    }

    QStringList parts = fullPath.split('/');

    // ----------------------
    // 顶层字段：id
    // ----------------------
    if (path == "id") {
        root.id = value;
        qDebug() << " 顶层 id 赋值";
        return;
    }

    // ----------------------
    // 顶层字段：name（空data时为顶层，否则为data内部name）
    // ----------------------
    if (path == "name") {
        if (root.data.isEmpty()) {
            root.name = value;
            qDebug() << " 顶层 name 赋值";
            return;
        } else {
            fullPath = "data/name";
            parts = fullPath.split('/');
            qDebug() << " 自动修正为 data/name";
        }
    }

    // ----------------------
    // 必须以 data/ 开头，否则忽略
    // ----------------------
    if (parts.size() < 2 || parts[0] != "data") {
        qDebug() << " 非 data 结构，忽略";
        return;
    }

    // ----------------------
    // 定位到对应的 data 项
    // ----------------------
    DataItem* targetData = nullptr;

    // 根据code匹配/新建data项
    if (parts[1] == "code") {
        for (auto& d : root.data) {
            if (d.code == value) {
                targetData = &d;
                break;
            }
        }
        if (!targetData) {
            root.data.append(DataItem());
            targetData = &root.data.last();
            qDebug() << " 新建 data 项：" << value;
        }
    }

    // 未匹配到则使用最后一个data项
    if (!targetData) {
        if (root.data.isEmpty()) root.data.append(DataItem());
        targetData = &root.data.last();
    }

    // ----------------------
    // data 基础字段赋值（code/name/start/length等）
    // ----------------------
    if (parts.size() == 2) {
        QString f = parts[1];
        if (f == "code") targetData->code = value;
        else if (f == "name") targetData->name = value;
        else if (f == "dataType") targetData->dataType = value;
        else if (f == "start") targetData->start = value.toInt();
        else if (f == "length") targetData->length = value.toInt();
        else if (f == "switch_bytbit") targetData->switch_bytbit = value.toInt();

        qDebug() << " data 字段：" << f << " = " << value;
        return;
    }

    // ----------------------
    // byt 字段赋值
    // ----------------------
    if (parts[1] == "byt") {
        if (targetData->byt.isEmpty()) targetData->byt.append(BytItem());
        BytItem& byt = targetData->byt.last();
        QString f = parts[2];

        if (f == "code")   byt.code = value;
        else if (f == "min")    byt.min = value;
        else if (f == "max")    byt.max = value;
        else if (f == "unit")   byt.unit = value;
        else if (f == "Offset") byt.Offset = value;
        else if (f == "factor") byt.factor = value;
        else if (f == "switch_result") byt.switch_result = value.toInt();
        else if (f == "result") byt.result = value;

        qDebug() << " byt 字段：" << f << " = " << value;
        return;
    }

    // ----------------------
    // bit 字段赋值（支持自动新建多个bit项）
    // ----------------------
    if (parts[1] == "bit") {
        // 规则：设置name时自动新建一个bit项，实现多bit功能
        if (parts.size() == 3 && parts[2] == "name") {
            targetData->bit.append(BitItem());
            qDebug() << " 新建 bit 项：" << value;
        }

        if (targetData->bit.isEmpty()) {
            targetData->bit.append(BitItem());
        }
        BitItem& bit = targetData->bit.last();

        // bit自身字段：name/bit_start/bit_length
        if (parts.size() == 3) {
            QString f = parts[2];
            if (f == "name") bit.name = value;
            else if (f == "bit_start") bit.bit_start = value.toInt();
            else if (f == "bit_length") bit.bit_length = value.toInt();

            qDebug() << " bit 字段：" << f << " = " << value;
            return;
        }

        // ----------------------
        // bit 内部 Message 子项赋值
        // ----------------------
        if (parts.size() >= 4 && parts[2] == "Message") {
            if (bit.Message.isEmpty()) bit.Message.append(BitMessageItem());
            BitMessageItem& msg = bit.Message.last();
            QString f = parts[3];

            if (f == "code")   msg.code = value;
            else if (f == "min")    msg.min = value;
            else if (f == "max")    msg.max = value;
            else if (f == "unit")   msg.unit = value;
            else if (f == "Offset") msg.Offset = value;
            else if (f == "factor") msg.factor = value;
            else if (f == "switch_result") msg.switch_result = value.toInt();
            else if (f == "result") msg.result = value;

            qDebug() << " Message 字段：" << f << " = " << value;
            return;
        }
    }

    // 无法识别的路径输出日志
    qDebug() << " 无法识别路径：" << path;
}

// ============================================================
// 删除选中节点：同步删除界面节点 + DataManager数据
// ============================================================
void DropAreaWidget::deleteSelectedNode()
{
    auto item = m_tree->currentItem();
    if (!item) return;

    // 弹出确认对话框
    if (QMessageBox::question(this,"确认","确认删除该节点？") != QMessageBox::Yes)
        return;

    // 获取节点路径
    QString path = getItemPath(item);

    // 保存删除操作，用于撤销
    saveDeleteState(item);

    // 删除界面节点
    delete item;

    // 同步删除DataManager中对应code的数据项
    auto& root = DataManager::instance()->getRoot();
    for (auto it = root.data.begin(); it != root.data.end();)
    {
        // 匹配规则：节点名 == code
        if (it->code == path)
        {
            it = root.data.erase(it);
        }
        else
        {
            ++it;
        }
    }

    // 清空右侧编辑区显示
    m_nodeNameLabel->setText("未选中节点");
    m_valueEdit->clear();
}

// ============================================================
// 导出JSON：调用数据管理器保存文件
// ============================================================
void DropAreaWidget::exportJson()
{
    DataManager::instance()->saveJsonFile();
}

// ============================================================
// 撤销上一步操作（支持：拖放、删除、编辑值）
// ============================================================
void DropAreaWidget::undoLastAction()
{
    if (m_undoStack.isEmpty())
    {
        QMessageBox::information(this,"提示","无操作可撤销");
        return;
    }

    // 取出最后一步操作
    auto act = m_undoStack.last();
    m_undoStack.pop_back();

    // 根据操作类型执行撤销
    if (act.type == Drop)
    {
        // 撤销拖放：删除对应节点
        auto parent = getItemByPath(act.parentPath);
        for (int i=0;i<act.texts.size();++i)
        {
            if (parent)
                delete parent->takeChild(act.index+i);
            else
                delete m_tree->takeTopLevelItem(act.index+i);
        }
    }
    else if (act.type == Delete)
    {
        // 撤销删除：恢复节点
        auto parent = getItemByPath(act.parentPath);
        auto item = new QTreeWidgetItem;
        item->setText(0, act.texts[0]);
        if (parent)
            parent->insertChild(act.index, item);
        else
            m_tree->insertTopLevelItem(act.index, item);
    }
    else if (act.type == EditValue)
    {
        // 撤销编辑：恢复旧值
        auto item = getItemByPath(act.parentPath);
        if (item)
        {
            item->setText(1, act.oldValue);
            m_valueEdit->setText(act.oldValue);
            updateDataManagerByPath(act.parentPath, act.oldValue);
        }
    }
}

// ============================================================
// 获取节点完整路径（从顶层到当前节点，用/分隔）
// 示例：data/GCU_Voltage/byt/code
// ============================================================
QString DropAreaWidget::getItemPath(QTreeWidgetItem* item)
{
    if (!item) return "";
    QString path = item->text(0);
    // 向上递归拼接父节点路径
    while (item->parent())
    {
        item = item->parent();
        path = item->text(0) + "/" + path;
    }
    return path;
}

// ============================================================
// 根据路径字符串反向查找树节点
// ============================================================
QTreeWidgetItem* DropAreaWidget::getItemByPath(const QString& path)
{
    if (path.isEmpty()) return nullptr;
    auto parts = path.split('/');
    QTreeWidgetItem* cur = nullptr;

    // 第一步：查找顶层节点
    for (int i=0;i<m_tree->topLevelItemCount();++i)
    {
        if (m_tree->topLevelItem(i)->text(0) == parts[0])
        {
            cur = m_tree->topLevelItem(i);
            break;
        }
    }
    if (!cur) return nullptr;

    // 第二步：逐层查找子节点
    for (int i=1;i<parts.size();++i)
    {
        bool ok = false;
        for (int k=0;k<cur->childCount();++k)
        {
            if (cur->child(k)->text(0) == parts[i])
            {
                cur = cur->child(k);
                ok = true;
                break;
            }
        }
        if (!ok) return nullptr;
    }
    return cur;
}

// ============================================================
// 保存【拖放】操作记录（用于撤销）
// ============================================================
void DropAreaWidget::saveDropState(const QStringList& t, QTreeWidgetItem* p, int i)
{
    UndoAction act;
    act.type = Drop;
    act.texts = t;
    act.parentPath = getItemPath(p);
    act.index = i;
    m_undoStack.append(act);
}

// ============================================================
// 保存【删除】操作记录（用于撤销）
// ============================================================
void DropAreaWidget::saveDeleteState(QTreeWidgetItem* item)
{
    UndoAction act;
    act.type = Delete;
    act.texts << item->text(0);
    act.parentPath = getItemPath(item->parent());
    // 获取节点在父项中的位置
    act.index = item->parent() ? item->parent()->indexOfChild(item)
                              : m_tree->indexOfTopLevelItem(item);
    m_undoStack.append(act);
}

// ============================================================
// 保存【编辑值】操作记录（用于撤销）
// ============================================================
void DropAreaWidget::saveEditState(QTreeWidgetItem* item, const QString& oldValue, const QString& newValue)
{
    UndoAction act;
    act.type = EditValue;
    act.parentPath = getItemPath(item);
    act.oldValue = oldValue;
    act.newValue = newValue;
    m_undoStack.append(act);
}
