import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts
import QtQuick.Dialogs
import QtQuick.Window

ApplicationWindow {
    id: root

    // 明暗开关（驱动 Material.theme；不再用自定义 Theme）
    property bool dark: false

    // ── Material 主题（跨平台）：由 dark 属性驱动 Material 明暗，关掉阴影保持极简 ──
    Material.theme: root.dark ? Material.Dark : Material.Light
    Material.elevation: 0

    // ── 响应式断点 ──
    // 窄屏（手机 / 竖屏小窗）→「单栏 + 抽屉」；宽屏（桌面）→ 三栏常驻。
    // 同一份 QML 同时适配 Windows 与 Android，无需平台分支。
    readonly property bool compact: width < 700
    // 窄屏抽屉当前展开的面板："groups" / "members" / ""
    property string drawerOpen: ""

    width: Math.min(1360, Screen.width)
    height: Math.min(860, Screen.height)
    // 注意：最小尺寸不能绑定到 compact —— 那会形成「要变小得先变小」的死锁，
    // 导致窗口永远缩不到断点以下（手机上被锁死在宽屏形态）。
    minimumWidth: 320
    minimumHeight: 420
    visible: true
    title: qsTr("元宝 Bot GUI")
    color: Material.background

    // ════════════════ 状态 ════════════════
    property var groups: []
    property var members: []
    property var bots: []
    property string currentGroup: ""
    property int currentBotIndex: 0
    property string lastMsgId: ""
    property var quoteMsg: null
    property string pendingText: ""
    property bool showMembers: true
    property string selfId: ""

    // ── 通道切换：yuanbao（元宝）/ qqbot / weixin ──
    property string currentChannel: "yuanbao"
    property var channelConversations: []
    property string currentPeer: ""
    property bool currentPeerIsGroup: false

    // ── 手动思考气泡（三平台统一由前端控制）──
    property bool bubbleOn: false
    property string lastSenderId: ""
    property string toastText: ""
    property string toastType: "info"
    property var inFlight: ({})

    // 待发媒体队列（图片/文件/视频，可多选 → 批量发图）
    property var mediaQueue: []
    // 上传任务队列（串行执行）
    property var uploadQueue: []
    // 媒体发完后要发送的文本内容
    property var pendingSend: null
    // 本次输入已选择的 @ 目标
    property var atTargets: []
    // 高级选项
    property bool advancedOpen: false

    // ════════════════ 顶栏 ════════════════
    // ── 内联组件：MessageBubble（原 MessageBubble.qml）──
    // 单条消息气泡：文本 / 引用块 / 贴纸 / 图片 / 文件 / 视频
    // 右键消息 = 选择引用
    component MessageBubble: Item {
        id: bubbleRoot

        property var msg: ({})
        property int listIndex: 0
        property bool isSelf: false

        // 右键 / 长按 弹出消息菜单（引用、复制、删除）
        signal menuRequested(var m, int idx, real px, real py)

        implicitHeight: bubble.height + 14

        readonly property color fg: isSelf ? "#ffffff" : Material.foreground

        // 图片异步加载：主线程绝不阻塞（图片 base64 在工作线程转换）
        property string imgSource: ""
        property string imgKey: ""
        property bool imgFailed: false

        Component.onCompleted: bubbleRoot.loadImage()
        onMsgChanged: bubbleRoot.loadImage()
        onListIndexChanged: bubbleRoot.loadImage()

        Connections {
            target: api
            function onResponse(key, data) {
                if (key !== bubbleRoot.imgKey || bubbleRoot.imgKey === "")
                    return
                if (data && data.dataUrl)
                    bubbleRoot.imgSource = data.dataUrl
            }
        }

        Rectangle {
            id: bubble
            anchors.top: parent.top
            anchors.topMargin: 6
            anchors.left: bubbleRoot.isSelf ? undefined : parent.left
            anchors.right: bubbleRoot.isSelf ? parent.right : undefined
            anchors.leftMargin: bubbleRoot.isSelf ? 0 : 16
            anchors.rightMargin: bubbleRoot.isSelf ? 16 : 0

            // ⚠️ 宽度必须「纯计算」，绝不能依赖 contentCol.implicitWidth：
            // Text(wrapMode) 的 implicitWidth 又由宽度决定，会形成绑定循环 → 主线程 100% 占用。
            width: Math.min(bubbleRoot.estimatedWidth(), Math.max(bubbleRoot.width * 0.72, 200))
            height: contentCol.implicitHeight + 22
            radius: 12
            color: bubbleRoot.isSelf ? Material.primary : Material.dialogColor
            border.width: bubbleRoot.isSelf ? 0 : 1
            border.color: Material.dividerColor

            Column {
                id: contentCol
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                anchors.margins: 11
                spacing: 5

                // ── 头部：发送者 + 时间 ──
                // 发送者名可能很长：用 fillWidth+elide 限制在气泡内，避免溢出盖住相邻 UI
                RowLayout {
                    spacing: 6
                    width: parent.width

                    Text {
                        Layout.fillWidth: true
                        text: bubbleRoot.isSelf ? (bubbleRoot.msg.sender_name || "我")
                                                : (bubbleRoot.msg.sender_name || bubbleRoot.msg.sender_id || "?")
                        color: bubbleRoot.fg
                        font.pixelSize: 11
                        font.bold: true
                        elide: Text.ElideRight
                    }

                    Text {
                        text: api.formatTime(bubbleRoot.msg.time || bubbleRoot.msg.timestamp || "")
                        color: bubbleRoot.isSelf ? Qt.rgba(1, 1, 1, 0.55)
                                                 : Material.hintTextColor
                        font.pixelSize: 11
                    }
                }

                // ── 引用块 ──
                Rectangle {
                    width: parent.width
                    height: quoteCol.implicitHeight + 12
                    visible: !!(bubbleRoot.msg.quote
                                && (bubbleRoot.msg.quote.desc || bubbleRoot.msg.quote.sender_nickname))
                    radius: 8
                    color: bubbleRoot.isSelf ? Qt.rgba(1, 1, 1, 0.16) : Material.dialogColor

                    Rectangle {
                        width: 3
                        height: parent.height - 8
                        anchors.left: parent.left
                        anchors.leftMargin: 4
                        anchors.verticalCenter: parent.verticalCenter
                        radius: 2
                        color: bubbleRoot.isSelf ? "#ffffff" : Material.dividerColor
                    }

                    Column {
                        id: quoteCol
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.leftMargin: 13
                        anchors.rightMargin: 8
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: 1

                        Text {
                            width: parent.width
                            text: bubbleRoot.msg.quote
                                  ? (bubbleRoot.msg.quote.sender_nickname || bubbleRoot.msg.quote.sender_id || "?")
                                  : ""
                            color: bubbleRoot.isSelf ? "#ffffff" : Material.primary
                            font.pixelSize: 11
                            font.bold: true
                            elide: Text.ElideRight
                        }

                        Text {
                            width: parent.width
                            text: bubbleRoot.msg.quote ? (bubbleRoot.msg.quote.desc || "") : ""
                            color: bubbleRoot.isSelf ? Qt.rgba(1, 1, 1, 0.8) : Material.hintTextColor
                            font.pixelSize: 12
                            elide: Text.ElideRight
                            maximumLineCount: 2
                            wrapMode: Text.WrapAnywhere
                        }
                    }
                }

                // ── 图片（异步加载，失败有兜底提示）──
                Image {
                    id: msgImage
                    visible: bubbleRoot.imgSource !== "" && status !== Image.Error
                    source: bubbleRoot.imgSource
                    // 不能超过气泡内容宽度，否则图片溢出盖住相邻 UI
                    width: Math.min(parent.width, 260, sourceSize.width > 0 ? sourceSize.width : 200)
                    height: sourceSize.width > 0
                            ? Math.min(sourceSize.height * (width / sourceSize.width), 320)
                            : 0
                    fillMode: Image.PreserveAspectFit
                    asynchronous: true
                    cache: true
                    sourceSize.width: 520
                    onStatusChanged: {
                        if (status === Image.Error) {
                            bubbleRoot.imgFailed = true
                        } else if (status === Image.Ready) {
                            bubbleRoot.imgFailed = false
                        }
                    }
                }

                Text {
                    width: parent.width
                    visible: bubbleRoot.imgFailed
                    text: "[图片加载失败]"
                    color: bubbleRoot.fg
                    font.pixelSize: 12
                }

                // ── 文本 ──
                Text {
                    width: parent.width
                    visible: (bubbleRoot.msg.content || "") !== ""
                    text: bubbleRoot.msg.content || ""
                    color: bubbleRoot.fg
                    font.pixelSize: 14
                    wrapMode: Text.WrapAnywhere
                    textFormat: Text.PlainText
                    lineHeight: 1.35
                }

                // ── 媒体占位（贴纸 / 文件 / 视频）──
                Text {
                    width: parent.width
                    visible: bubbleRoot.mediaLabel() !== ""
                    text: bubbleRoot.mediaLabel()
                    color: bubbleRoot.fg
                    font.pixelSize: 12
                    wrapMode: Text.WrapAnywhere
                }
            }
        }

        MouseArea {
            anchors.fill: bubble
            acceptedButtons: Qt.LeftButton | Qt.RightButton
            // 桌面：右键弹菜单；触屏：长按弹菜单（同一份代码兼顾两端）
            onClicked: function (mouse) {
                if (mouse.button === Qt.RightButton) {
                    var p = bubbleRoot.mapToItem(null, mouse.x, mouse.y)
                    bubbleRoot.menuRequested(bubbleRoot.msg, bubbleRoot.listIndex, p.x, p.y)
                }
            }
            onPressAndHold: {
                var c = bubbleRoot.mapToItem(null, bubble.width / 2, bubble.height / 2)
                bubbleRoot.menuRequested(bubbleRoot.msg, bubbleRoot.listIndex, c.x, c.y)
            }
        }

        // 估算气泡宽度（纯函数：只读 msg 与主题常量，不依赖任何布局属性 → 无绑定循环）
        function estimatedWidth() {
            var t = msg.content || ""
            if (t === "" && msg.quote)
                t = msg.quote.desc || ""
            if (t === "" && msg.media_info)
                return 190
            if (t === "")
                return 150

            var lines = t.split("\n")
            var maxLen = 0
            for (var i = 0; i < lines.length; i++) {
                if (lines[i].length > maxLen)
                    maxLen = lines[i].length
            }
            if (maxLen > 46) maxLen = 46
            return Math.max(maxLen * 14 * 0.66 + 46, 150)
        }

        function mediaLabel() {
            var mi = msg.media_info
            if (!mi) return ""
            var t = mi.type || ""
            if (t === "sticker")
                return "[贴纸] " + (mi.sticker_name || "")
            if (t === "file")
                return "[文件] " + (mi.file_name || "")
            if (t === "video")
                return "[视频] " + (mi.name || "")
            if (t === "image")
                return msg.content ? "" : "[图片]"
            return ""
        }

        function rawImageUrl() {
            var mi = msg.media_info
            if (!mi || mi.type !== "image") return ""
            var urls = mi.image_urls || []
            if (urls.length === 0) return ""
            return String(urls[0])
        }

        function loadImage() {
            var u = bubbleRoot.rawImageUrl()
            if (u === "") {
                bubbleRoot.imgSource = ""
                bubbleRoot.imgKey = ""
                return
            }
            if (u.indexOf("http://") === 0 || u.indexOf("https://") === 0 || u.indexOf("data:") === 0) {
                bubbleRoot.imgSource = u
                bubbleRoot.imgKey = ""
                return
            }
            var k = "img_" + (msg.msg_id || "") + "_" + listIndex
            if (bubbleRoot.imgKey === k && bubbleRoot.imgSource !== "") return
            bubbleRoot.imgKey = k
            api.fetchDataUrl(k, "/api/image-proxy?resourceId=" + encodeURIComponent(u))
        }
    }

    // ── 内联组件：StickerPanel（原 StickerPanel.qml）──
    // 贴纸面板：异步拉取贴纸列表 + 异步加载每个贴纸图标（不阻塞界面）
    component StickerPanel: Popup {
        id: panel
        property bool dark: false
        Material.theme: dark ? Material.Dark : Material.Light
        width: 480
        height: 400
        padding: 10
        modal: false
        closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
        anchors.centerIn: Overlay.overlay

        signal stickerPicked(string name)

        property bool loaded: false
        property string filter: ""

        ListModel { id: stickerModel }

        function loadStickers(force) {
            if (panel.loaded && !force) return
            api.fetch("stickers", "/api/stickers")
        }

        function applyStickers(list) {
            panel.loaded = true
            stickerModel.clear()
            for (var i = 0; i < list.length; i++) {
                var s = list[i]
                stickerModel.append({
                    "name": s.name || "",
                    "sid": s.id || "",
                    "icon": s.icon || "",
                    "iconData": ""      // 图标 dataUrl（异步填充；不能叫 data，与 Item.data 冲突）
                })
            }
            loadVisibleIcons()
        }

        // 逐个异步请求图标（工作线程转换 base64）
        function loadVisibleIcons() {
            for (var i = 0; i < stickerModel.count; i++) {
                var it = stickerModel.get(i)
                if (it.iconData !== "" || it.icon === "") continue
                api.fetchDataUrl("stickerIcon_" + i, it.icon)
            }
        }

        onOpened: loadStickers(false)

        Connections {
            target: api

            function onResponse(key, data) {
                if (key === "stickers") {
                    if (data && data.stickers)
                        panel.applyStickers(data.stickers)
                    return
                }
                if (key.indexOf("stickerIcon_") !== 0)
                    return
                if (!data || !data.dataUrl)
                    return
                var idx = parseInt(key.substring("stickerIcon_".length))
                if (idx >= 0 && idx < stickerModel.count)
                    stickerModel.setProperty(idx, "iconData", data.dataUrl)
            }
        }

        // 背景交给 Material 默认弹窗表面（随明暗主题），不再手写
        contentItem: ColumnLayout {
            spacing: 8

            RowLayout {
                Layout.fillWidth: true
                spacing: 8

                Text {
                    text: "贴纸（" + stickerModel.count + "）"
                    color: Material.foreground
                    font.pixelSize: 14
                    font.bold: true
                }

                Item { Layout.fillWidth: true }

                TextField {
                    Layout.preferredWidth: 150
                    placeholderText: "搜索贴纸"
                    font.pixelSize: 12
                    selectByMouse: true
                    onTextChanged: panel.filter = text.trim()
                }

                Button {
                    text: "刷新"
                    flat: true
                    onClicked: panel.loadStickers(true)
                }
            }

            GridView {
                id: grid
                Layout.fillWidth: true
                Layout.fillHeight: true
                clip: true
                cellWidth: 86
                cellHeight: 86
                model: stickerModel

                delegate: Rectangle {
                    required property int index
                    required property string name
                    required property string iconData

                    width: 80
                    height: 80
                    radius: 8
                    color: gridMouse.containsMouse ? Qt.rgba(Material.primary.r, Material.primary.g, Material.primary.b, 0.15) : Material.dialogColor
                    visible: panel.filter === "" || name.indexOf(panel.filter) >= 0

                    Image {
                        anchors.fill: parent
                        anchors.margins: 6
                        source: iconData
                        fillMode: Image.PreserveAspectFit
                        asynchronous: true
                        cache: true
                        visible: iconData !== ""
                    }

                    Text {
                        anchors.centerIn: parent
                        visible: iconData === ""
                        text: name.substring(0, 4)
                        color: Material.hintTextColor
                        font.pixelSize: 11
                        wrapMode: Text.Wrap
                        width: parent.width - 8
                        horizontalAlignment: Text.AlignHCenter
                    }

                    MouseArea {
                        id: gridMouse
                        anchors.fill: parent
                        hoverEnabled: true
                        onClicked: {
                            panel.stickerPicked(name)
                            panel.close()
                        }
                    }

                    ToolTip.visible: gridMouse.containsMouse
                    ToolTip.text: name
                }
            }

            Text {
                Layout.fillWidth: true
                visible: stickerModel.count === 0
                text: panel.loaded ? "没有可用贴纸" : "加载中…"
                color: Material.hintTextColor
                font.pixelSize: 12
            }
        }
    }

    // ── 内联组件：ChannelsDialog（原 ChannelsDialog.qml）──
    // 多平台通道面板：QQ Bot（Bot API v2）/ 微信 ClawBot（扫码登录 + 长轮询）
    // 全部请求走 QtApi 异步桥；打开后每 2s 轮询一次状态，不阻塞界面。
    component ChannelsDialog: Dialog {
        id: dlg
        property bool dark: false

        // ── Material 主题（跨平台）：由 dark 属性驱动 Material 明暗，关掉阴影保持极简 ──
        Material.theme: dark ? Material.Dark : Material.Light
        Material.elevation: 0
        title: "设置与通道"
        modal: true
        width: 660
        height: 760
        anchors.centerIn: Overlay.overlay

        signal toastRequested(string text, string type)

        property var qqStatus: ({})
        property var wxStatus: ({})
        property string wxQrImg: ""
        property string wxTicket: ""
        property bool busy: false
        property bool loading: false
        property bool saving: false
        property string cfgPath: ""
        // AppID 只在打开面板时自动填一次；之后用户输入的值不会被 2 秒轮询覆盖
        property bool qqIdFilled: false

        onOpened: {
            refreshAll()
            loadSettings()
            pollTimer.start()
        }
        onClosed: {
            pollTimer.stop()
            // 关闭面板时复位：下次打开若输入框仍为空，允许再从后端回填一次
            dlg.qqIdFilled = false
        }

        Timer {
            id: pollTimer
            interval: 2000
            repeat: true
            onTriggered: dlg.refreshAll()
        }

        Connections {
            target: api

            function onResponse(key, data) {
                if (key === "settings") {
                    dlg.loading = false
                    if (data)
                        dlg.applySettings(data)
                    return
                }
                if (key === "saveSettings") {
                    dlg.saving = false
                    if (data && data.ok === false) {
                        dlg.toastRequested(data.error || "保存失败", "error")
                        return
                    }
                    dlg.toastRequested("设置已保存", "success")
                    dlg.loadSettings()
                    return
                }
                if (key === "qqbotStatus") {
                    dlg.busy = false
                    dlg.qqStatus = data || ({})
                    // AppID 只回填一次：用户开始输入后（qqIdFilled=true）绝不再覆盖，
                    // 否则每 2 秒轮询会把正在输入的内容清空。
                    if (!dlg.qqIdFilled && qqAppId.text === "" && (dlg.qqStatus.app_id || "") !== "")
                        qqAppId.text = dlg.qqStatus.app_id
                    return
                }
                if (key === "weixinStatus") {
                    dlg.wxStatus = data || ({})
                    if (dlg.wxStatus.qrcode_img)
                        dlg.wxQrImg = dlg.wxStatus.qrcode_img
                    return
                }
                if (key === "qqbotConnect") {
                    dlg.busy = false
                    if (data && data.ok === false)
                        dlg.toastRequested(data.error || data.status || "连接失败", "error")
                    else
                        dlg.toastRequested("QQ Bot 正在连接…", "success")
                    dlg.loadQQ()
                    return
                }
                if (key === "qqbotDisconnect") {
                    dlg.busy = false
                    dlg.toastRequested("QQ Bot 已断开", "info")
                    dlg.loadQQ()
                    return
                }
                if (key === "qqbotSend") {
                    if (data && data.ok === false)
                        dlg.toastRequested(data.error || "发送失败", "error")
                    else
                        dlg.toastRequested("已发送到 QQ", "success")
                    return
                }
                if (key === "weixinLogin") {
                    if (data && data.qrcode_img)
                        dlg.wxQrImg = data.qrcode_img
                    if (data && data.ok === false)
                        dlg.toastRequested("获取二维码失败：" + (data.state || ""), "error")
                    else
                        dlg.toastRequested("请用微信扫码登录", "info")
                    dlg.loadWx()
                    return
                }
                if (key === "weixinLogout") {
                    dlg.wxQrImg = ""
                    dlg.toastRequested("微信已退出登录", "info")
                    dlg.loadWx()
                    return
                }
                if (key === "weixinSend") {
                    if (data && data.ok === false)
                        dlg.toastRequested(data.error || "发送失败", "error")
                    else
                        dlg.toastRequested("已发送到微信", "success")
                    return
                }
                if (key === "qqbotSendMedia") {
                    if (data && data.ok === false)
                        dlg.toastRequested(data.error || "媒体发送失败", "error")
                    else
                        dlg.toastRequested("媒体已发送到 QQ", "success")
                    return
                }
                if (key === "weixinSendMedia") {
                    if (data && data.ok === false)
                        dlg.toastRequested(data.error || "媒体发送失败", "error")
                    else
                        dlg.toastRequested("媒体已发送到微信", "success")
                    return
                }
                if (key === "qqbotSendRaw") {
                    if (data && data.ok === false)
                        dlg.toastRequested(data.error || "高级消息发送失败", "error")
                    else
                        dlg.toastRequested("高级消息已发送", "success")
                    return
                }
                if (key === "weixinTyping") {
                    if (data && data.ok === false)
                        dlg.toastRequested("typing 设置失败（需先收到过该用户消息）", "error")
                    return
                }
                if (key === "weixinRealnameQuery") {
                    var st = data && data.auth_status !== undefined ? data.auth_status : -1
                    var txt = st === 1 ? "实名已通过" : (st === 0 ? "尚未完成实名" : (st === 2 ? "实名未通过" : (st === 3 ? "ticket 无效" : "未知状态")))
                    dlg.toastRequested(txt, st === 1 ? "success" : "info")
                    return
                }
                if (key === "weixinMedia") {
                    if (!data || !data.from_user_id) {
                        dlg.toastRequested("还没有收到带媒体的消息", "info")
                        return
                    }
                    var ext = data.item_type === 2 ? ".jpg"
                            : (data.item_type === 5 ? ".mp4" : (data.item_type === 3 ? ".amr" : ".bin"))
                    api.send("weixinDownload", "/api/weixin/download", {
                        "full_url": data.full_url || "",
                        "encrypt_query_param": data.encrypt_query_param || "",
                        "aes_key": data.aes_key || "",
                        "save_path": "logs/media_" + Date.now() + ext
                    })
                    return
                }
                if (key === "weixinDownload") {
                    if (data && data.ok === false)
                        dlg.toastRequested(data.error || "媒体下载失败", "error")
                    else
                        dlg.toastRequested("媒体已保存到 logs/ 目录", "success")
                    return
                }
                if (key === "weixinRealname") {
                    if (data && data.ok === true && data.ticket)
                        dlg.wxTicket = data.ticket
                    if (data && data.ok === true && data.auth_url)
                        dlg.toastRequested("请在手机打开实名链接完成认证", "info")
                    else
                        dlg.toastRequested((data && data.error) || "获取实名链接失败", "error")
                    return
                }
            }
        }

        // ── 通用设置（原 SettingsDialog 合并于此）──
        function loadSettings() {
            if (dlg.loading) return
            dlg.loading = true
            api.fetch("settings", "/api/settings")
        }

        function applySettings(r) {
            dlg.cfgPath = r.config_path || ""
            keyField.text = r.app_key || ""
            secretField.text = ""
            secretField.placeholderText = r.app_secret_set ? "已配置（留空则不修改）" : "未配置"
            heartbeatField.value = r.heartbeat_interval || 30
            msgLogCheck.checked = r.msg_log_enabled === true
            recallCheck.checked = r.recall_monitor_enabled === true
            forwardCheck.checked = r.forward_mode_enabled === true
            atOnlyCheck.checked = r.forward_at_only === true
            atYbCheck.checked = r.forward_at_yuanbao === true
        }

        function saveSettings() {
            if (dlg.saving) return
            var body = {
                "heartbeat_interval": heartbeatField.value,
                "msg_log_enabled": msgLogCheck.checked,
                "recall_monitor_enabled": recallCheck.checked,
                "forward_mode_enabled": forwardCheck.checked,
                "forward_at_only": atOnlyCheck.checked,
                "forward_at_yuanbao": atYbCheck.checked
            }
            if (keyField.text.trim() !== "")
                body["app_key"] = keyField.text.trim()
            if (secretField.text.trim() !== "")
                body["app_secret"] = secretField.text.trim()
            dlg.saving = true
            api.send("saveSettings", "/api/settings", body)
        }

        function refreshAll() {
            loadQQ()
            loadWx()
        }
        function loadQQ() { api.fetch("qqbotStatus", "/api/qqbot/status") }
        function loadWx() { api.fetch("weixinStatus", "/api/weixin/status") }

        function qqConnect() {
            var id = qqAppId.text.trim()
            var sec = qqSecret.text.trim()
            if (id === "" || sec === "")
                return dlg.toastRequested("请先填写 QQ AppID 与 AppSecret", "error")
            dlg.busy = true
            api.send("qqbotConnect", "/api/qqbot/connect", { "app_id": id, "app_secret": sec })
        }
        function qqDisconnect() {
            dlg.busy = true
            api.send("qqbotDisconnect", "/api/qqbot/disconnect", {})
        }
        function qqSend() {
            var t = qqTarget.text.trim()
            var c = qqContent.text.trim()
            if (t === "" || c === "")
                return dlg.toastRequested("请填写目标 openid 和内容", "error")
            api.send("qqbotSend", "/api/qqbot/send", { "target": t, "text": c, "is_group": qqIsGroup.checked })
        }

        function wxLogin() {
            dlg.wxQrImg = ""
            api.send("weixinLogin", "/api/weixin/login", {})
        }
        function wxLogout() { api.send("weixinLogout", "/api/weixin/logout", {}) }
        function wxSend() {
            var t = wxTarget.text.trim()
            var c = wxContent.text.trim()
            if (t === "" || c === "")
                return dlg.toastRequested("请填写目标用户 ID 和内容", "error")
            api.send("weixinSend", "/api/weixin/send", { "to_user_id": t, "text": c })
        }

        function qqSendRaw() {
            var tg = qqTarget.text.trim()
            var js = qqRawJson.text.trim()
            if (tg === "" || js === "") {
                dlg.toastRequested("请填写目标 openid 与消息 JSON", "error")
                return
            }
            api.send("qqbotSendRaw", "/api/qqbot/send-raw", {
                "target": tg,
                "is_group": qqIsGroup.checked,
                "payload_json": js
            })
        }

        function wxTyping(on) {
            var tg = wxTarget.text.trim()
            if (tg === "") {
                dlg.toastRequested("请先填写目标用户 ID", "error")
                return
            }
            api.send("weixinTyping", "/api/weixin/typing", { "to_user_id": tg, "on": on })
        }

        function wxRealnameQuery() {
            if (dlg.wxTicket === "") {
                dlg.toastRequested("请先点「实名绑定」获取 ticket", "error")
                return
            }
            api.send("weixinRealnameQuery", "/api/weixin/realname-query", { "ticket": dlg.wxTicket })
        }

        function qqPickMedia(fileType) {
            if (qqTarget.text.trim() === "")
                return dlg.toastRequested("请先填写目标 openid", "error")
            qqFilePicker.fileType = fileType
            qqFilePicker.open()
        }

        function qqSendMedia() {
            var t = qqTarget.text.trim()
            var u = qqMediaUrl.text.trim()
            if (t === "" || u === "")
                return dlg.toastRequested("请填写目标 openid 与媒体 URL", "error")
            api.send("qqbotSendMedia", "/api/qqbot/send-media", {
                "target": t,
                "url": u,
                "file_type": 1,
                "is_group": qqIsGroup.checked
            })
        }

        function wxPickMedia(mediaType) {
            if (wxTarget.text.trim() === "")
                return dlg.toastRequested("请先填写目标用户 ID", "error")
            wxFilePicker.mediaType = mediaType
            wxFilePicker.open()
        }

        function wxSubmitPin() {
            var c = wxPin.text.trim()
            if (c === "") return
            api.send("weixinPin", "/api/weixin/verify-code", { "code": c })
            dlg.toastRequested("验证码已提交，等待下一次轮询", "info")
        }

        function wxRealname() {
            api.fetch("weixinRealname", "/api/weixin/realname-auth")
        }

        // 两步：先取最近一条入站媒体信息，再请求下载解密
        function wxDownloadMedia() {
            api.fetch("weixinMedia", "/api/weixin/media")
        }

        // QQ 本地媒体选择：走 file_data（Base64 直传），无需公网 URL
        FileDialog {
            id: qqFilePicker
            property int fileType: 1
            title: fileType === 1 ? "选择图片" : "选择文件"
            fileMode: FileDialog.OpenFile
            nameFilters: fileType === 1
                         ? ["图片 (*.png *.jpg *.jpeg *.gif *.webp)", "所有文件 (*)"]
                         : ["所有文件 (*)"]
            onAccepted: {
                var p = api.urlToLocalPath(String(selectedFile))
                api.send("qqbotSendMedia", "/api/qqbot/send-media", {
                    "target": qqTarget.text.trim(),
                    "file_path": p,
                    "file_type": fileType,
                    "is_group": qqIsGroup.checked
                })
            }
        }

        // 媒体选择（QtQuick.Dialogs：跨平台，Android 走 SAF）
        FileDialog {
            id: wxFilePicker
            property int mediaType: 3
            title: mediaType === 1 ? "选择图片" : "选择文件"
            fileMode: FileDialog.OpenFile
            nameFilters: mediaType === 1
                         ? ["图片 (*.png *.jpg *.jpeg *.gif *.webp)", "所有文件 (*)"]
                         : ["所有文件 (*)"]
            onAccepted: {
                var p = api.urlToLocalPath(String(selectedFile))
                api.send("weixinSendMedia", "/api/weixin/send-media", {
                    "to_user_id": wxTarget.text.trim(),
                    "file_path": p,
                    "media_type": mediaType
                })
            }
        }

        contentItem: ScrollView {
            id: scroll
            clip: true
            contentWidth: availableWidth

            ColumnLayout {
                width: scroll.availableWidth
                spacing: 10

                // ═══════════ QQ Bot ═══════════
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 8
                    Text { text: "QQ Bot"; color: Material.foreground; font.pixelSize: 14; font.bold: true }
                    Rectangle {
                        Layout.preferredWidth: 9; Layout.preferredHeight: 9; radius: 5
                        color: dlg.qqStatus.connected === true ? "#16a34a"
                             : (dlg.qqStatus.running === true ? "#f59e0b" : Material.hintTextColor)
                    }
                    Text {
                        Layout.fillWidth: true
                        text: (dlg.qqStatus.status || "未启动")
                              + (dlg.qqStatus.msg_count ? ("　·　收到 " + dlg.qqStatus.msg_count + " 条") : "")
                        color: Material.hintTextColor
                        font.pixelSize: 12
                        elide: Text.ElideRight
                    }
                }

                GridLayout {
                    columns: 2
                    columnSpacing: 10
                    rowSpacing: 8
                    Layout.fillWidth: true

                    Text { text: "AppID"; color: Material.foreground; font.pixelSize: 12 }
                    TextField {
                        id: qqAppId
                        Layout.fillWidth: true
                        placeholderText: "QQ 开放平台机器人 AppID"
                        // ⚠️ 不能用 text: dlg.qqStatus.app_id 绑定：
                        //    2 秒轮询每次刷新状态都会覆盖用户正在输入的内容。
                        //    改为打开面板时自动填一次（见 onOpened / qqbotStatus 分支）。
                        selectByMouse: true
                        onTextEdited: dlg.qqIdFilled = true
                    }
                    Text { text: "AppSecret"; color: Material.foreground; font.pixelSize: 12 }
                    TextField {
                        id: qqSecret
                        Layout.fillWidth: true
                        placeholderText: "AppSecret（留空沿用已保存的）"
                        echoMode: TextInput.Password
                        selectByMouse: true
                    }
                }

                RowLayout {
                    Layout.fillWidth: true
                    spacing: 8
                    Button { text: "连接"; enabled: !dlg.busy; onClicked: dlg.qqConnect() }
                    Button { text: "断开"; enabled: !dlg.busy && dlg.qqStatus.running === true; onClicked: dlg.qqDisconnect() }
                    Item { Layout.fillWidth: true }
                    Button { text: "刷新"; flat: true; onClicked: dlg.refreshAll() }
                }

                Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: Material.dividerColor; Layout.topMargin: 2; Layout.bottomMargin: 2 }

                GridLayout {
                    columns: 2
                    columnSpacing: 10
                    rowSpacing: 8
                    Layout.fillWidth: true
                    Text { text: "目标 openid"; color: Material.foreground; font.pixelSize: 12 }
                    TextField {
                        id: qqTarget
                        Layout.fillWidth: true
                        placeholderText: "群聊填 group_openid，私聊填用户 openid"
                        selectByMouse: true
                    }
                }
                CheckBox { id: qqIsGroup; text: "目标是群聊（group_openid）"; checked: true; font.pixelSize: 12 }
                TextField { id: qqContent; Layout.fillWidth: true; placeholderText: "要发送的文本"; selectByMouse: true }

                RowLayout {
                    Layout.fillWidth: true
                    spacing: 8
                    Button { text: "发送到 QQ"; enabled: dlg.qqStatus.connected === true; onClicked: dlg.qqSend() }
                    Button { text: "发本地图片"; enabled: dlg.qqStatus.connected === true; onClicked: dlg.qqPickMedia(1) }
                    Button { text: "发本地文件"; enabled: dlg.qqStatus.connected === true; onClicked: dlg.qqPickMedia(4) }
                    Button { text: "发媒体(URL)"; enabled: dlg.qqStatus.connected === true; onClicked: dlg.qqSendMedia() }
                    Item { Layout.fillWidth: true }
                }

                TextField {
                    id: qqMediaUrl
                    Layout.fillWidth: true
                    placeholderText: "媒体公网 URL（file_type: 1图片/2视频/3语音/4文件；本地文件需分片上传，暂不支持）"
                    selectByMouse: true
                }

                RowLayout {
                    Layout.fillWidth: true
                    spacing: 8
                    Button { text: "发视频"; enabled: dlg.qqStatus.connected === true; onClicked: dlg.qqPickMedia(2) }
                    Button { text: "发语音"; enabled: dlg.qqStatus.connected === true; onClicked: dlg.qqPickMedia(3) }
                    Item { Layout.fillWidth: true }
                }

                TextField {
                    id: qqRawJson
                    Layout.fillWidth: true
                    placeholderText: '高级消息 JSON：{"msg_type":2,"markdown":{"content":"# 标题"},"keyboard":{"id":"62"}}'
                    selectByMouse: true
                }
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 8
                    Button {
                        text: "发高级消息"
                        enabled: dlg.qqStatus.connected === true
                        onClicked: dlg.qqSendRaw()
                    }
                    Text {
                        Layout.fillWidth: true
                        text: "支持 markdown+按钮(keyboard)、ark、embed；自动带 msg_id 走被动回复"
                        color: Material.hintTextColor
                        font.pixelSize: 11
                        elide: Text.ElideRight
                    }
                }

                Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: Material.dividerColor; Layout.topMargin: 6; Layout.bottomMargin: 6 }

                // ═══════════ 微信 ClawBot ═══════════
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 8
                    Text { text: "微信 ClawBot"; color: Material.foreground; font.pixelSize: 14; font.bold: true }
                    Rectangle {
                        Layout.preferredWidth: 9; Layout.preferredHeight: 9; radius: 5
                        color: dlg.wxStatus.logged_in === true ? "#16a34a"
                             : (dlg.wxStatus.login_state && dlg.wxStatus.login_state !== "idle" ? "#f59e0b" : Material.hintTextColor)
                    }
                    Text {
                        Layout.fillWidth: true
                        text: dlg.wxStatus.logged_in === true
                              ? ("已登录　·　收到 " + (dlg.wxStatus.msg_count || 0) + " 条")
                              : (dlg.wxStatus.login_state || "未登录")
                        color: Material.hintTextColor
                        font.pixelSize: 12
                        elide: Text.ElideRight
                    }
                }

                RowLayout {
                    Layout.fillWidth: true
                    spacing: 8
                    Button {
                        text: "扫码登录"
                        enabled: dlg.wxStatus.logged_in !== true
                        onClicked: dlg.wxLogin()
                    }
                    Button {
                        text: "退出登录"
                        enabled: dlg.wxStatus.logged_in === true
                        onClicked: dlg.wxLogout()
                    }
                    Item { Layout.fillWidth: true }
                }

                Image {
                    Layout.alignment: Qt.AlignHCenter
                    visible: dlg.wxQrImg !== "" && dlg.wxStatus.logged_in !== true
                    source: dlg.wxQrImg
                    Layout.preferredWidth: 200
                    Layout.preferredHeight: 200
                    fillMode: Image.PreserveAspectFit
                    asynchronous: true
                    cache: false
                }

                Text {
                    Layout.fillWidth: true
                    visible: dlg.wxStatus.logged_in !== true
                    text: "点「扫码登录」后用微信扫码并在手机上确认；登录成功后自动开始长轮询收消息。"
                    color: Material.hintTextColor
                    font.pixelSize: 11
                    wrapMode: Text.Wrap
                }

                GridLayout {
                    columns: 2
                    columnSpacing: 10
                    rowSpacing: 8
                    Layout.fillWidth: true
                    Text { text: "目标用户 ID"; color: Material.foreground; font.pixelSize: 12 }
                    TextField {
                        id: wxTarget
                        Layout.fillWidth: true
                        placeholderText: "对方 ilink_user_id（收到消息后会自动记录 context_token）"
                        selectByMouse: true
                    }
                }
                TextField { id: wxContent; Layout.fillWidth: true; placeholderText: "要发送的文本"; selectByMouse: true }

                RowLayout {
                    Layout.fillWidth: true
                    spacing: 8
                    Button {
                        text: "发送图片"
                        enabled: dlg.wxStatus.logged_in === true
                        onClicked: dlg.wxPickMedia(1)
                    }
                    Button {
                        text: "发送文件"
                        enabled: dlg.wxStatus.logged_in === true
                        onClicked: dlg.wxPickMedia(3)
                    }
                    Button {
                        text: "发送视频"
                        enabled: dlg.wxStatus.logged_in === true
                        onClicked: dlg.wxPickMedia(2)
                    }
                    Button {
                        text: "实名绑定"
                        onClicked: dlg.wxRealname()
                    }
                    Button {
                        text: "下载最近媒体"
                        enabled: dlg.wxStatus.logged_in === true
                        onClicked: dlg.wxDownloadMedia()
                    }
                    Button {
                        text: "输入中"
                        enabled: dlg.wxStatus.logged_in === true
                        onClicked: dlg.wxTyping(true)
                    }
                    Button {
                        text: "查实名结果"
                        onClicked: dlg.wxRealnameQuery()
                    }
                    Item { Layout.fillWidth: true }
                    Button {
                        text: "发送到微信"
                        enabled: dlg.wxStatus.logged_in === true
                        onClicked: dlg.wxSend()
                    }
                }

                // PIN 验证码（登录状态含 need_verifycode 时出现）
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 8
                    visible: (dlg.wxStatus.login_state || "").indexOf("need_verifycode") >= 0
                    Text { text: "验证码"; color: Material.foreground; font.pixelSize: 12 }
                    TextField {
                        id: wxPin
                        Layout.preferredWidth: 140
                        placeholderText: "手机微信上显示的数字"
                        selectByMouse: true
                    }
                    Button { text: "提交"; onClicked: dlg.wxSubmitPin() }
                    Item { Layout.fillWidth: true }
                }

                Text {
                    Layout.fillWidth: true
                    text: "QQ Bot：AppID/AppSecret → AccessToken → WS 网关；发消息走 HTTP Bot API v2。\n"
                          + "微信：扫码登录 → HTTP 长轮询 getupdates；发消息走 sendmessage。\n"
                          + "（微信媒体收发暂未实现：需 AES-128-ECB + CDN 上传）"
                    color: Material.hintTextColor
                    font.pixelSize: 11
                    wrapMode: Text.Wrap
                }

                // ═══════════ 通用设置（合并自原 SettingsDialog）═══════════
                Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: Material.dividerColor; Layout.topMargin: 6 }

                Text {
                    Layout.fillWidth: true
                    visible: dlg.cfgPath !== ""
                    text: "当前配置文件：" + dlg.cfgPath
                    color: Material.hintTextColor
                    font.pixelSize: 11
                    wrapMode: Text.WrapAnywhere
                }

                Text {
                    text: "元宝凭证"
                    color: Material.hintTextColor
                    font.pixelSize: 12
                    font.bold: true
                    Layout.topMargin: 6
                }
                GridLayout {
                    columns: 2
                    columnSpacing: 10
                    rowSpacing: 8
                    Layout.fillWidth: true
                    Text { text: "AppKey"; color: Material.foreground; font.pixelSize: 12 }
                    TextField { id: keyField; Layout.fillWidth: true; placeholderText: "元宝开放平台 AppKey"; selectByMouse: true }
                    Text { text: "AppSecret"; color: Material.foreground; font.pixelSize: 12 }
                    TextField { id: secretField; Layout.fillWidth: true; selectByMouse: true; echoMode: TextInput.Password }
                }

                Text {
                    text: "运行参数"
                    color: Material.hintTextColor
                    font.pixelSize: 12
                    font.bold: true
                    Layout.topMargin: 6
                }
                GridLayout {
                    columns: 2
                    columnSpacing: 10
                    rowSpacing: 8
                    Layout.fillWidth: true
                    Text { text: "心跳间隔（秒）"; color: Material.foreground; font.pixelSize: 12 }
                    SpinBox { id: heartbeatField; from: 5; to: 600; editable: true; Layout.fillWidth: true }
                }

                Text {
                    text: "功能开关"
                    color: Material.hintTextColor
                    font.pixelSize: 12
                    font.bold: true
                    Layout.topMargin: 6
                }
                CheckBox { id: msgLogCheck; text: "记录消息日志"; font.pixelSize: 12 }
                CheckBox { id: recallCheck; text: "撤回监控"; font.pixelSize: 12 }
                CheckBox { id: forwardCheck; text: "启用代理转发模式"; font.pixelSize: 12 }
                CheckBox { id: atOnlyCheck; text: "仅转发 @ 机器人的消息"; enabled: forwardCheck.checked; font.pixelSize: 12; leftPadding: 28 }
                CheckBox { id: atYbCheck; text: "转发时 @ 元宝"; enabled: forwardCheck.checked; font.pixelSize: 12; leftPadding: 28 }

                Text {
                    Layout.fillWidth: true
                    text: "连接状态：" + api.statusText
                          + "\nBot ID：" + (api.botId || "（未鉴权）")
                          + "\n消息日志：" + (msgLogCheck.checked ? "开启" : "关闭")
                    color: Material.foreground
                    font.pixelSize: 12
                    wrapMode: Text.Wrap
                }

                RowLayout {
                    Layout.fillWidth: true
                    Layout.topMargin: 6
                    spacing: 8
                    Button {
                        text: "清空代理队列"
                        onClicked: {
                            api.send("clearQueue", "/api/forward-mode/clear-queue", {})
                            dlg.toastRequested("代理队列已清空", "success")
                        }
                    }
                    Item { Layout.fillWidth: true }
                    Button {
                        text: dlg.saving ? "保存中…" : "保存设置"
                        enabled: !dlg.saving
                        onClicked: dlg.saveSettings()
                    }
                }

                RowLayout {
                    Layout.fillWidth: true
                    Layout.topMargin: 6
                    Item { Layout.fillWidth: true }
                    Button { text: "关闭"; onClicked: dlg.close() }
                }
            }
        }
    }

    header: Rectangle {
        height: 54
        color: Material.dialogColor

        Rectangle {
            width: parent.width
            height: 1
            anchors.bottom: parent.bottom
            color: Material.dividerColor
        }

        RowLayout {
            anchors.fill: parent
            anchors.leftMargin: 14
            anchors.rightMargin: 14
            spacing: 8

            // 窄屏：群列表抽屉开关
            Button {
                visible: root.compact
                text: "☰"
                flat: true
                implicitWidth: 40
                onClicked: root.drawerOpen = (root.drawerOpen === "groups" ? "" : "groups")
            }

            Text {
                text: "元宝派"
                color: Material.foreground
                font.pixelSize: 16
                font.bold: true
                elide: Text.ElideRight
            }

            ComboBox {
                id: channelCombo
                Layout.preferredWidth: 104
                model: ["元宝", "QQ", "微信"]
                currentIndex: root.currentChannel === "yuanbao" ? 0
                            : (root.currentChannel === "qqbot" ? 1 : 2)
                onActivated: function (i) {
                    root.switchChannel(i === 0 ? "yuanbao" : (i === 1 ? "qqbot" : "weixin"))
                }
            }

            ComboBox {
                id: botCombo
                Layout.preferredWidth: 156
                model: root.botNames()
                currentIndex: root.currentBotIndex
                onActivated: function (i) { root.switchBot(i) }
            }

            Button {
                text: api.connected ? "断开" : "连接"
                onClicked: root.toggleConnection()
            }

            // 布局内的元素必须用 Layout.preferred*，直接写 width/height 是未定义行为
            Rectangle {
                Layout.preferredWidth: 9
                Layout.preferredHeight: 9
                radius: 5
                color: api.connected ? "#16a34a"
                                     : (api.connecting ? "#f59e0b" : Material.hintTextColor)
            }

            // 状态文字：fillWidth 吸收剩余空间把右侧按钮推到边；elide 防止窄屏时溢出盖住按钮
            Text {
                text: api.statusText
                color: Material.hintTextColor
                font.pixelSize: 12
                Layout.fillWidth: true
                elide: Text.ElideRight
            }

            Button {
                text: root.dark ? "浅色" : "深色"
                onClicked: root.dark = !root.dark
            }

            // 宽屏：切换常驻成员侧栏
            Button {
                text: "成员"
                visible: !root.compact
                checkable: true
                checked: root.showMembers
                onClicked: root.showMembers = checked
            }
            // 窄屏：打开成员抽屉
            Button {
                text: "👥"
                visible: root.compact
                flat: true
                implicitWidth: 40
                onClicked: root.drawerOpen = (root.drawerOpen === "members" ? "" : "members")
            }

            // 通道与设置已合并为一个对话框
            Button {
                text: "设置"
                onClicked: channelsDialog.open()
            }
        }
    }

    // ════════════════ 主体三栏 ════════════════
    RowLayout {
        anchors.fill: parent
        anchors.topMargin: 1
        spacing: 0

        // ── 左栏：群列表（窄屏隐藏，改由抽屉展示）──
        Rectangle {
            Layout.preferredWidth: root.compact ? 0 : 220
            Layout.fillHeight: true
            visible: !root.compact
            color: Material.dialogColor

            ColumnLayout {
                anchors.fill: parent
                spacing: 0

                Text {
                    text: root.currentChannel === "yuanbao"
                                      ? ("群聊（" + root.groups.length + "）")
                                      : ((root.currentChannel === "qqbot" ? "QQ 会话" : "微信会话")
                                         + "（" + root.channelConversations.length + "）")
                    color: Material.hintTextColor
                    font.pixelSize: 12
                    font.bold: true
                    leftPadding: 14
                    topPadding: 12
                    bottomPadding: 8
                }

                ListView {
                    id: groupList
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    clip: true
                    model: root.currentChannel === "yuanbao" ? root.groups : root.channelConversations
                    spacing: 2
                    delegate: GroupRow {}
                }
            }

            Rectangle {
                width: 1
                height: parent.height
                anchors.right: parent.right
                color: Material.dividerColor
            }
        }

        // ── 中栏：消息 + 发送 ──
        // 用 Item + 锚点布局（而非 ColumnLayout 的 fillHeight 分配），
        // 保证发送区始终贴底占位、消息列表只占剩余高度。
        Item {
            Layout.fillWidth: true
            Layout.fillHeight: true

            ListView {
                id: msgList
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                anchors.bottom: sendBar.top
                clip: true
                model: root.currentChannel === "yuanbao" ? msgModel : channelMsgModel
                spacing: 2
                cacheBuffer: 400

                delegate: MessageBubble {
                    required property string raw
                    required property string senderId
                    required property int index

                    width: msgList.width
                    msg: root.parseMsg(raw)
                    listIndex: index
                    isSelf: root.selfId !== "" && senderId === root.selfId
                    onMenuRequested: function (m, idx, px, py) { root.openMsgMenu(m, idx, px, py) }
                }

                onCountChanged: Qt.callLater(function () { positionViewAtEnd() })

                Text {
                    anchors.centerIn: parent
                    visible: msgList.count === 0
                    text: api.connected ? "暂无消息" : "未连接"
                    color: Material.hintTextColor
                    font.pixelSize: 14
                }
            }

            // ── 发送区（固定贴底）──
            Rectangle {
                id: sendBar
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                // 用隐式高度自适应内容；对 NaN/0 做保护，避免发送区被算成 0 高度而看不见
                height: (sendCol.implicitHeight > 0) ? (sendCol.implicitHeight + 20) : 180
                color: Material.dialogColor

                Rectangle {
                    width: parent.width
                    height: 1
                    anchors.top: parent.top
                    color: Material.dividerColor
                }

                ColumnLayout {
                    id: sendCol
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.top: parent.top
                    anchors.margins: 10
                    spacing: 8

                    // ① 引用条
                    Rectangle {
                        Layout.fillWidth: true
                        Layout.preferredHeight: 30
                        visible: root.quoteMsg !== null
                        radius: 8
                        color: Material.dialogColor

                        RowLayout {
                            anchors.fill: parent
                            anchors.leftMargin: 10
                            anchors.rightMargin: 6
                            spacing: 6

                            Text {
                                text: "引用"
                                color: Material.primary
                                font.pixelSize: 11
                                font.bold: true
                            }

                            Text {
                                Layout.fillWidth: true
                                text: root.quoteMsg
                                      ? ((root.quoteMsg.sender || "?") + "：" + (root.quoteMsg.text || ""))
                                      : ""
                                color: Material.hintTextColor
                                font.pixelSize: 12
                                elide: Text.ElideRight
                            }

                            Button {
                                text: "×"
                                flat: true
                                implicitWidth: 26
                                implicitHeight: 22
                                onClicked: root.quoteMsg = null
                            }
                        }
                    }

                    // ② 待发媒体（图片缩略图 / 文件名）
                    Flow {
                        Layout.fillWidth: true
                        Layout.preferredHeight: visible ? implicitHeight : 0
                        visible: root.mediaQueue.length > 0
                        spacing: 8

                        Repeater {
                            model: root.mediaQueue

                            delegate: Rectangle {
                                required property var modelData
                                required property int index

                                width: modelData.type === "image" ? 66 : 150
                                height: 66
                                radius: 8
                                color: Material.dialogColor
                                border.width: 1
                                border.color: Material.dividerColor

                                Image {
                                    anchors.fill: parent
                                    anchors.margins: 2
                                    visible: modelData.type === "image"
                                    source: modelData.type === "image" ? modelData.path : ""
                                    fillMode: Image.PreserveAspectCrop
                                    asynchronous: true
                                    sourceSize.width: 130
                                }

                                Text {
                                    anchors.centerIn: parent
                                    visible: modelData.type !== "image"
                                    width: parent.width - 24
                                    text: (modelData.type === "video" ? "[视频] " : "[文件] ") + modelData.name
                                    color: Material.foreground
                                    font.pixelSize: 11
                                    elide: Text.ElideMiddle
                                    horizontalAlignment: Text.AlignHCenter
                                }

                                Rectangle {
                                    width: 18
                                    height: 18
                                    radius: 9
                                    anchors.right: parent.right
                                    anchors.top: parent.top
                                    anchors.margins: -4
                                    color: "#dc2626"

                                    Text {
                                        anchors.centerIn: parent
                                        text: "×"
                                        color: "#ffffff"
                                        font.pixelSize: 11
                                    }

                                    MouseArea {
                                        anchors.fill: parent
                                        onClicked: root.removeMedia(index)
                                    }
                                }
                            }
                        }
                    }

                    // ③ 输入行
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 8

                        // 背景/边框由 Material 的 TextArea 自带（单框），不再套 Frame 造成双框
                        ScrollView {
                            id: inputScroll
                            Layout.fillWidth: true
                            Layout.preferredHeight: 72
                            // 禁止横向滚动：输入只允许纵向增长，避免横向溢出盖住发送按钮
                            ScrollBar.horizontal.policy: ScrollBar.AlwaysOff

                            TextArea {
                                id: input
                                // 宽度绑定到 ScrollView 可用宽；否则长行 implicitWidth 会撑出容器盖住右侧 UI
                                width: inputScroll.availableWidth
                                placeholderText: "输入消息，Enter 发送，Shift+Enter 换行；输入 @ 可提及成员；右键消息可引用"
                                wrapMode: TextArea.WrapAnywhere
                                selectByMouse: true
                                font.pixelSize: 14
                                color: Material.foreground

                                onTextChanged: root.updateAtSuggest()
                                onCursorPositionChanged: root.updateAtSuggest()

                                Keys.onPressed: function (ev) {
                                    if ((ev.key === Qt.Key_Return || ev.key === Qt.Key_Enter)
                                            && !(ev.modifiers & Qt.ShiftModifier)) {
                                        ev.accepted = true
                                        root.sendAll()
                                    } else if (ev.key === Qt.Key_Escape) {
                                        atSuggest.close()
                                    }
                                }
                            }
                        }

                        Button {
                            text: root.uploadQueue.length > 0 ? "发送中…" : "发送"
                            Layout.preferredWidth: 88
                            Layout.preferredHeight: 72
                            enabled: (input.text.trim() !== "" || root.mediaQueue.length > 0)
                                     && root.uploadQueue.length === 0
                            onClicked: root.sendAll()
                        }
                    }

                    // ④ 工具条
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 6

                        Button { text: "🖼 图片"; flat: true; onClicked: root.pickMedia("image") }
                        Button { text: "📁 文件"; flat: true; onClicked: root.pickMedia("file") }
                        Button { text: "🎬 视频"; flat: true; onClicked: root.pickMedia("video") }
                        Button { text: "😀 贴纸"; flat: true; onClicked: stickerPanel.open() }
                        Button {
                            text: "💭 思考中"
                            flat: true
                            checkable: true
                            checked: root.bubbleOn
                            enabled: root.currentChannel !== "qqbot"
                            onClicked: root.toggleBubble()
                        }
                        Button {
                            text: "⚙ 高级"
                            flat: true
                            checkable: true
                            checked: root.advancedOpen
                            onClicked: root.advancedOpen = checked
                        }
                        // 原前端有「清空消息」，迁移时漏掉
                        Button {
                            text: "🧹 清空"
                            flat: true
                            enabled: root.currentChannel === "yuanbao"
                            onClicked: clearConfirm.open()
                        }

                        Item { Layout.fillWidth: true }

                        Text {
                            text: root.atTargets.length > 0 ? ("已选择 " + root.atTargets.length + " 个 @ 目标") : ""
                            color: Material.hintTextColor
                            font.pixelSize: 11
                        }
                    }

                    // ⑤ 高级选项：刷屏条数 / 间隔
                    RowLayout {
                        Layout.fillWidth: true
                        visible: root.advancedOpen
                        spacing: 10

                        Text { text: "刷屏条数"; color: Material.foreground; font.pixelSize: 12 }
                        SpinBox {
                            id: advCountBox
                            from: 1
                            to: 100
                            value: 1
                            editable: true
                        }

                        Text { text: "间隔（秒）"; color: Material.foreground; font.pixelSize: 12 }
                        SpinBox {
                            id: advIntervalBox
                            from: 1
                            to: 600
                            value: 2
                            editable: true
                        }

                        Text {
                            text: "条数 > 1 时按间隔连续发送"
                            color: Material.hintTextColor
                            font.pixelSize: 11
                        }
                    }
                }
            }
        }

        // ── 右栏：成员（窄屏隐藏，改由抽屉展示）──
        Rectangle {
            Layout.preferredWidth: (root.compact || !root.showMembers) ? 0 : 210
            Layout.fillHeight: true
            visible: !root.compact && root.showMembers && root.currentChannel === "yuanbao"
            color: Material.dialogColor

            Rectangle {
                width: 1
                height: parent.height
                anchors.left: parent.left
                color: Material.dividerColor
            }

            ColumnLayout {
                anchors.fill: parent
                spacing: 0

                Text {
                    text: "成员（" + root.members.length + "）"
                    color: Material.hintTextColor
                    font.pixelSize: 12
                    font.bold: true
                    leftPadding: 14
                    topPadding: 12
                    bottomPadding: 8
                }

                ListView {
                    id: memberList
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    clip: true
                    model: root.members
                    spacing: 2
                    delegate: MemberRow {}
                }
            }
        }
    }

    // ════════════════ @ 候选面板 ════════════════
    // 注意：这里刻意不用 Popup —— Popup 的 open/close 会切换焦点，进而再次触发
    // TextArea 的 cursorPositionChanged，导致 open/close 无限循环把主线程打满（界面未响应）。
    // 改用内联面板，只切换 visible，完全不碰焦点。
    // ════════════════ 可复用列表项（宽屏侧栏与窄屏抽屉共用同一份）════════════════
    component GroupRow: Rectangle {
        required property var modelData
        required property int index

        width: ListView.view ? ListView.view.width : 200
        height: 48
        radius: 8
        color: modelData.group_code === root.currentGroup ? Qt.rgba(Material.primary.r, Material.primary.g, Material.primary.b, 0.15) : "transparent"

        Column {
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.leftMargin: 12
            anchors.rightMargin: 12
            anchors.verticalCenter: parent.verticalCenter
            spacing: 2

            Text {
                width: parent.width
                text: modelData.group_name || modelData.group_code
                color: modelData.group_code === root.currentGroup ? Material.primary : Material.foreground
                font.pixelSize: 14
                elide: Text.ElideRight
            }
            Text {
                width: parent.width
                text: modelData.group_code
                color: Material.hintTextColor
                font.pixelSize: 11
                elide: Text.ElideMiddle
            }
        }

        MouseArea {
            anchors.fill: parent
            onClicked: {
                root.selectGroup(modelData.group_code)
                root.drawerOpen = ""
            }
        }
    }

    component MemberRow: Rectangle {
        required property var modelData
        required property int index

        width: ListView.view ? ListView.view.width : 200
        height: 40
        radius: 8
        color: memberMouse.containsMouse ? Qt.rgba(Material.primary.r, Material.primary.g, Material.primary.b, 0.15) : "transparent"

        RowLayout {
            anchors.fill: parent
            anchors.leftMargin: 12
            anchors.rightMargin: 10
            spacing: 8

            Rectangle {
                Layout.preferredWidth: 24
                Layout.preferredHeight: 24
                radius: 12
                color: Material.accent

                Text {
                    anchors.centerIn: parent
                    text: (modelData.nick_name || "?").substring(0, 1)
                    color: "#ffffff"
                    font.pixelSize: 11
                    font.bold: true
                }
            }

            Text {
                Layout.fillWidth: true
                text: modelData.nick_name || modelData.user_id
                color: Material.foreground
                font.pixelSize: 12
                elide: Text.ElideRight
            }
        }

        MouseArea {
            id: memberMouse
            anchors.fill: parent
            hoverEnabled: true
            acceptedButtons: Qt.LeftButton | Qt.RightButton
            // 桌面右键 / 触屏长按，都能插入 @（同一份代码）
            onClicked: function (mouse) {
                if (mouse.button === Qt.RightButton)
                    root.insertAt(modelData.user_id, modelData.nick_name)
            }
            onPressAndHold: root.insertAt(modelData.user_id, modelData.nick_name)
        }

        ToolTip.visible: memberMouse.containsMouse
        ToolTip.text: "右键 / 长按 @" + (modelData.nick_name || modelData.user_id)
    }

    // ════════════════ 窄屏抽屉（覆盖层，仅 compact 时出现）════════════════
    Rectangle {
        id: groupDrawer
        visible: root.compact && root.drawerOpen === "groups"
        z: 400
        anchors.left: parent.left
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        width: Math.min(280, root.width * 0.82)
        color: Material.dialogColor

        ColumnLayout {
            anchors.fill: parent
            spacing: 0

            RowLayout {
                Layout.fillWidth: true
                Layout.margins: 10

                Text {
                    Layout.fillWidth: true
                    text: root.currentChannel === "yuanbao"
                                      ? ("群聊（" + root.groups.length + "）")
                                      : ((root.currentChannel === "qqbot" ? "QQ 会话" : "微信会话")
                                         + "（" + root.channelConversations.length + "）")
                    color: Material.foreground
                    font.pixelSize: 14
                    font.bold: true
                }
                Button {
                    text: "×"
                    flat: true
                    implicitWidth: 32
                    onClicked: root.drawerOpen = ""
                }
            }

            ListView {
                Layout.fillWidth: true
                Layout.fillHeight: true
                clip: true
                model: root.currentChannel === "yuanbao" ? root.groups : root.channelConversations
                spacing: 2
                delegate: GroupRow {}
            }
        }
    }

    Rectangle {
        id: memberDrawer
        visible: root.compact && root.drawerOpen === "members"
        z: 400
        anchors.right: parent.right
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        width: Math.min(260, root.width * 0.82)
        color: Material.dialogColor

        ColumnLayout {
            anchors.fill: parent
            spacing: 0

            RowLayout {
                Layout.fillWidth: true
                Layout.margins: 10

                Text {
                    Layout.fillWidth: true
                    text: "成员（" + root.members.length + "）"
                    color: Material.foreground
                    font.pixelSize: 14
                    font.bold: true
                }
                Button {
                    text: "×"
                    flat: true
                    implicitWidth: 32
                    onClicked: root.drawerOpen = ""
                }
            }

            ListView {
                Layout.fillWidth: true
                Layout.fillHeight: true
                clip: true
                model: root.members
                spacing: 2
                delegate: MemberRow {}
            }
        }
    }

    ListModel { id: atListModel }

    Timer {
        id: atDebounce
        interval: 130
        onTriggered: root.doUpdateAtSuggest()
    }

    // @ 候选框：Popup 以输入框为 parent，相对父项定位 → 始终刚好贴在输入框正上方并跟随移动。
    // 背景交给 Material Popup 默认表面，不手写。
    Popup {
        id: atSuggest
        parent: input
        x: 0
        y: -height - 4
        width: Math.min(280, input.width)
        height: Math.min(200, atListModel.count * 30 + 8)
        padding: 4
        modal: false
        focus: false
        closePolicy: Popup.NoAutoClose
        Material.theme: root.dark ? Material.Dark : Material.Light

        contentItem: ListView {
            clip: true
            model: atListModel
            spacing: 2

            delegate: Rectangle {
                required property int index
                required property string nick

                width: atSuggest.width - 8
                height: 30
                radius: 8
                color: atMouse.containsMouse ? Qt.rgba(Material.primary.r, Material.primary.g, Material.primary.b, 0.15) : "transparent"

                Text {
                    anchors.fill: parent
                    anchors.leftMargin: 10
                    text: "@" + nick
                    color: Material.foreground
                    font.pixelSize: 12
                    verticalAlignment: Text.AlignVCenter
                    elide: Text.ElideRight
                }

                MouseArea {
                    id: atMouse
                    anchors.fill: parent
                    hoverEnabled: true
                    onClicked: root.pickAt(index)
                }
            }
        }
    }

    // ════════════════ 文件选择（QtQuick.Dialogs：跨平台）════════════════
    // Windows/macOS/Linux 走系统对话框；Android 自动走 SAF（存储访问框架），
    // 选中项可能是 content:// URI —— 由 api.urlToLocalPath() 统一转换后交给后端读取。
    FileDialog {
        id: imagePicker
        title: "选择图片（可多选）"
        fileMode: FileDialog.OpenFiles
        nameFilters: ["图片 (*.png *.jpg *.jpeg *.gif *.bmp *.webp)", "所有文件 (*)"]
        onAccepted: root.addMediaUrls("image", selectedFiles)
    }

    FileDialog {
        id: filePicker
        title: "选择文件"
        fileMode: FileDialog.OpenFiles
        nameFilters: ["所有文件 (*)"]
        onAccepted: root.addMediaUrls("file", selectedFiles)
    }

    FileDialog {
        id: videoPicker
        title: "选择视频"
        fileMode: FileDialog.OpenFiles
        nameFilters: ["视频 (*.mp4 *.mov *.avi *.mkv *.flv *.wmv *.webm)", "所有文件 (*)"]
        onAccepted: root.addMediaUrls("video", selectedFiles)
    }

    StickerPanel {
        id: stickerPanel
        dark: root.dark
        onStickerPicked: function (name) { root.sendSticker(name) }
    }

    // 右键消息菜单
    Menu {
        id: msgMenu
        property var targetMsg: null
        property int targetIndex: -1

        MenuItem {
            text: "引用"
            enabled: msgMenu.targetMsg !== null
            onTriggered: root.setQuote(msgMenu.targetMsg, msgMenu.targetIndex)
        }
        MenuItem {
            text: "复制内容"
            enabled: msgMenu.targetMsg !== null
            onTriggered: api.copyText(msgMenu.targetMsg && msgMenu.targetMsg.content
                                      ? msgMenu.targetMsg.content : "")
        }
        MenuSeparator {}
        MenuItem {
            text: "删除消息"
            enabled: msgMenu.targetMsg !== null && (msgMenu.targetMsg.msg_id || "") !== ""
            onTriggered: root.deleteMessage(msgMenu.targetMsg)
        }
    }

    ChannelsDialog {
        id: channelsDialog
        dark: root.dark
        onToastRequested: function (text, type) { root.showToast(text, type) }
    }

    // 清空消息前的二次确认（后端会同时清空内存缓存与日志文件，不可恢复）
    Dialog {
        id: clearConfirm
        modal: true
        title: "清空消息"
        width: 380
        anchors.centerIn: Overlay.overlay
        Material.theme: root.dark ? Material.Dark : Material.Light
        Material.elevation: 0

        contentItem: ColumnLayout {
            spacing: 12
            Text {
                Layout.fillWidth: true
                text: "将清空全部消息缓存与 logs/ 下的消息日志，且不可恢复。确定继续？"
                color: Material.foreground
                font.pixelSize: 13
                wrapMode: Text.WrapAnywhere
            }
            RowLayout {
                Layout.fillWidth: true
                spacing: 8
                Item { Layout.fillWidth: true }
                Button { text: "取消"; onClicked: clearConfirm.close() }
                Button { text: "确定清空"; onClicked: { clearConfirm.close(); root.clearMessages() } }
            }
        }
    }

    // ════════════════ 消息模型 ════════════════
    ListModel { id: msgModel }
    ListModel { id: channelMsgModel }   // QQ / 微信通道消息

    // ════════════════ 提示条 ════════════════
    Rectangle {
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.top: parent.top
        anchors.topMargin: 72
        width: Math.min(toastLabel.implicitWidth + 36, root.width - 80)
        height: 38
        radius: 19
        visible: root.toastText !== ""
        color: root.toastType === "error" ? "#dc2626"
                                          : (root.toastType === "success" ? "#16a34a" : "#3a3a3c")
        z: 100

        Text {
            id: toastLabel
            anchors.centerIn: parent
            text: root.toastText
            color: "#ffffff"
            font.pixelSize: 12
            elide: Text.ElideRight
            width: Math.min(implicitWidth, root.width - 110)
        }

        Timer {
            id: toastTimer
            interval: 2400
            onTriggered: root.toastText = ""
        }
    }

    // ════════════════ 定时刷新 ════════════════
    Timer {
        interval: 3000
        running: true
        repeat: true
        onTriggered: {
            if (root.currentChannel === "yuanbao")
                root.refreshMessages()
            else
                root.loadChannelMessages()
        }
    }

    Timer {
        interval: 8000
        running: true
        repeat: true
        onTriggered: {
            if (root.currentChannel === "yuanbao") {
                root.loadGroups()
                if (root.showMembers)
                    root.loadMembers()
            } else {
                root.loadChannelConversations()
            }
        }
    }

    // ════════════════ 桥信号 ════════════════
    Connections {
        target: api

        function onResponse(key, data) {
            root.inFlight[key] = false

            if (key === "bots") {
                root.applyBots(data)
            } else if (key === "groups") {
                root.applyGroups(data)
            } else if (key === "members") {
                root.applyMembers(data)
            } else if (key === "messages") {
                root.applyMessages(data)
            } else if (key === "chConv") {
                root.applyChannelConversations(data)
            } else if (key === "chMsg") {
                root.applyChannelMessages(data)
            } else if (key === "switchBot") {
                root.afterSwitchBot(data)
            } else if (key === "deleteMsg") {
                if (data && data.ok === false) {
                    root.showToast(data.error || "删除失败", "error")
                } else {
                    root.removeMessageFromModel(msgMenu.targetMsg ? (msgMenu.targetMsg.msg_id || "") : "")
                    root.showToast("已删除该消息", "success")
                    Qt.callLater(root.refreshMessages)
                }
            } else if (key === "clearMsgs") {
                if (data && data.ok === false) {
                    root.showToast(data.error || "清空失败", "error")
                } else {
                    msgModel.clear()
                    root.lastMsgId = ""
                    root.showToast("消息已清空", "success")
                }
            } else if (key === "bubble") {
                if (data && data.ok === false) {
                    root.bubbleOn = false
                    root.showToast(data.error || "气泡操作失败", "error")
                }
            } else if (key === "send" || key === "sendReply") {
                root.afterSend(data)
            } else if (key === "upload") {
                root.afterUpload(data)
            } else if (key === "sendSticker") {
                if (data && data.ok === false)
                    root.showToast(data.error || "贴纸发送失败", "error")
                else
                    root.showToast("贴纸已发送", "success")
            }
        }

        function onStatusChanged() {
            if (api.connected && root.selfId !== api.botId)
                root.selfId = api.botId
            if (api.connected && root.groups.length === 0) {
                root.loadBots()
                root.loadGroups()
                root.refreshMessages()
            }
        }

        function onToast(text, type) { root.showToast(text, type) }
    }

    Component.onCompleted: {
        root.loadBots()
        root.loadGroups()
        root.refreshMessages()
    }



    // ════════════════ 基础逻辑 ════════════════
    function botNames() {
        var out = []
        for (var i = 0; i < bots.length; i++)
            out.push(bots[i].name || ("Bot " + (i + 1)))
        return out
    }

    function parseMsg(raw) {
        try { return JSON.parse(raw) } catch (e) { return {} }
    }

    function showToast(text, type) {
        root.toastText = text
        root.toastType = type || "info"
        toastTimer.restart()
    }

    // ════════════ 通道切换 ════════════
    function switchChannel(ch) {
        if (ch === root.currentChannel) return
        root.resetBubble()
        root.currentChannel = ch
        root.currentPeer = ""
        root.drawerOpen = ""
        channelMsgModel.clear()
        root.channelConversations = []
        root.inFlight = ({})
        if (ch === "yuanbao") {
            root.loadGroups()
            root.refreshMessages()
            root.loadMembers()
        } else {
            root.loadChannelConversations()
        }
    }

    function loadChannelConversations() {
        if (root.currentChannel === "yuanbao") return
        request("chConv", "/api/channels/conversations?channel=" + root.currentChannel)
    }

    function loadChannelMessages() {
        if (root.currentChannel === "yuanbao" || root.currentPeer === "") return
        request("chMsg", "/api/channels/messages?channel=" + root.currentChannel
                + "&peer=" + encodeURIComponent(root.currentPeer) + "&limit=200")
    }

    function applyChannelConversations(data) {
        if (!data || !data.conversations) return
        var arr = []
        for (var i = 0; i < data.conversations.length; i++) {
            var c = data.conversations[i]
            arr.push({
                "group_code": c.peer,
                "group_name": c.sender || c.peer,
                "last_message": (c.count ? (c.count + " 条 · ") : "") + (c.last || ""),
                "is_group": c.is_group === true
            })
        }
        root.channelConversations = arr
        if (root.currentPeer === "" && arr.length > 0) {
            root.currentPeer = arr[0].group_code
            root.currentPeerIsGroup = arr[0].is_group === true
            root.loadChannelMessages()
        }
    }

    function applyChannelMessages(data) {
        if (!data || !data.messages) return
        channelMsgModel.clear()
        for (var i = 0; i < data.messages.length; i++) {
            var m = data.messages[i]
            channelMsgModel.append({ "raw": JSON.stringify(m), "senderId": m.sender || "" })
        }
    }

    function selectPeer(peer, isGroup) {
        root.resetBubble()
        root.currentPeer = peer
        root.currentPeerIsGroup = isGroup === true
        channelMsgModel.clear()
        root.loadChannelMessages()
    }

    // ── 手动思考气泡：元宝=心跳，微信=typing，QQ=无接口 ──
    function bubbleTarget() {
        if (root.currentChannel === "yuanbao")
            return root.lastSenderId
        return root.currentPeer
    }

    function bubbleBody(action) {
        return {
            "channel": root.currentChannel,
            "action": action,
            "target": root.bubbleTarget(),
            "is_group": root.currentChannel === "yuanbao" ? true : root.currentPeerIsGroup,
            "group": root.currentChannel === "yuanbao" ? root.currentGroup : ""
        }
    }

    function resetBubble() {
        if (!root.bubbleOn) return
        if (root.bubbleTarget() !== "")
            root.post("bubble", "/api/bubble", root.bubbleBody("finish"))
        root.bubbleOn = false
    }

    function toggleBubble() {
        if (root.currentChannel === "qqbot") {
            root.bubbleOn = false
            root.showToast("QQ 开放平台没有思考气泡接口", "error")
            return
        }
        if (root.bubbleTarget() === "") {
            root.bubbleOn = false
            root.showToast("先选择会话或等收到一条消息", "error")
            return
        }
        var on = !root.bubbleOn
        root.post("bubble", "/api/bubble", root.bubbleBody(on ? "start" : "finish"))
        root.bubbleOn = on
        root.showToast(on ? "已点亮思考气泡" : "已收起思考气泡", "success")
    }

    function sendChannelText(text) {
        if (root.currentPeer === "") {
            root.showToast("请先在左侧选择一个会话", "error")
            return
        }
        if (root.currentChannel === "qqbot") {
            root.post("send", "/api/qqbot/send", {
                "target": root.currentPeer,
                "text": text,
                "is_group": root.currentPeerIsGroup
            })
        } else if (root.currentChannel === "weixin") {
            root.post("send", "/api/weixin/send", {
                "to_user_id": root.currentPeer,
                "text": text
            })
        }
    }

    function request(key, url) {
        if (root.inFlight[key] === true) return
        root.inFlight[key] = true
        api.fetch(key, url)
    }

    function post(key, url, body) {
        if (root.inFlight[key] === true) return
        root.inFlight[key] = true
        api.send(key, url, body)
    }

    function msgUrl() {
        var url = "/api/messages?limit=100"
        if (root.currentGroup)
            url += "&group_code=" + encodeURIComponent(root.currentGroup)
        return url
    }

    // 打开跨平台文件选择框（QML FileDialog）
    function pickMedia(type) {
        if (type === "image")
            imagePicker.open()
        else if (type === "video")
            videoPicker.open()
        else
            filePicker.open()
    }

    // FileDialog 选中项 → 后端可读路径（Android 的 content:// 原样保留）
    function addMediaUrls(type, urls) {
        if (!urls || urls.length === 0)
            return
        var paths = []
        for (var i = 0; i < urls.length; i++)
            paths.push(api.urlToLocalPath(String(urls[i])))
        root.addMediaPaths(type, paths)
    }

    // ════════════════ 连接 / Bot / 群 ════════════════
    function toggleConnection() {
        root.inFlight = ({})
        if (api.connected) {
            api.disconnectBot()
            showToast("已断开", "info")
        } else {
            api.connectBot()
            showToast("正在连接…", "info")
        }
    }

    function loadBots() { request("bots", "/api/bots") }

    function applyBots(data) {
        if (!data || !data.bots) return
        root.bots = data.bots
        root.currentBotIndex = data.current !== undefined ? data.current : 0
    }

    function switchBot(index) {
        if (index === root.currentBotIndex) return
        if (root.inFlight["switchBot"] === true) return
        root.inFlight["switchBot"] = true
        api.send("switchBot", "/api/bot/switch", { "index": index })
    }

    function afterSwitchBot(data) {
        if (!data || data.ok === false) {
            showToast((data && data.error) || "切换失败", "error")
            root.loadBots()
            return
        }
        root.currentBotIndex = data.current !== undefined ? data.current : root.currentBotIndex
        root.selfId = api.botId
        msgModel.clear()
        root.lastMsgId = ""
        root.quoteMsg = null
        root.groups = []
        root.members = []
        root.mediaQueue = []
        root.atTargets = []
        root.inFlight = ({})
        root.loadBots()
        root.loadGroups()
        root.loadMembers()
        root.refreshMessages()
        showToast("已切换到 " + (data.name || ("Bot " + (root.currentBotIndex + 1))), "success")
    }

    function loadGroups() { request("groups", "/api/groups") }

    function applyGroups(data) {
        if (!data || !data.groups) return
        root.groups = data.groups
        if (!root.currentGroup && data.groups.length > 0) {
            root.currentGroup = data.groups[0].group_code
            root.loadMembers()
            root.refreshMessages()
        }
    }

    function selectGroup(code) {
        if (root.currentChannel !== "yuanbao") {
            var g = null
            for (var i = 0; i < root.channelConversations.length; i++)
                if (root.channelConversations[i].group_code === code) g = root.channelConversations[i]
            root.selectPeer(code, g ? g.is_group === true : false)
            return
        }
        if (code === root.currentGroup) return
        root.currentGroup = code
        msgModel.clear()
        root.lastMsgId = ""
        root.inFlight = ({})
        root.mediaQueue = []
        post("groupSwitch", "/api/groups/switch", { "group_code": code })
        root.loadMembers()
        root.refreshMessages()
    }

    function loadMembers() {
        if (!root.currentGroup) return
        request("members", "/api/members?group_code=" + encodeURIComponent(root.currentGroup))
    }

    function applyMembers(data) {
        if (data && data.members)
            root.members = data.members
    }

    function refreshMessages() { request("messages", msgUrl()) }

    function applyMessages(data) {
        if (!data || !data.messages) return
        var arr = data.messages

        // 无新消息则直接返回（避免每轮都重建列表造成持续 CPU 占用）
        if (arr.length > 0 && root.lastMsgId !== ""
                && arr[arr.length - 1].msg_id === root.lastMsgId)
            return
        if (arr.length === 0 && msgModel.count === 0)
            return

        var start = 0
        if (root.lastMsgId !== "") {
            var found = -1
            for (var i = arr.length - 1; i >= 0; i--) {
                if (arr[i].msg_id === root.lastMsgId) { found = i; break }
            }
            if (found < 0) msgModel.clear()
            else start = found + 1
        } else if (msgModel.count > 0) {
            msgModel.clear()
        }

        for (var j = start; j < arr.length; j++) {
            var m = arr[j]
            msgModel.append({ "raw": JSON.stringify(m), "senderId": m.sender_id || "" })
            if (m.sender_id && m.sender_id !== root.selfId)
                root.lastSenderId = m.sender_id
        }
        if (arr.length > 0)
            root.lastMsgId = arr[arr.length - 1].msg_id
    }

    // ════════════════ 引用 / @ ════════════════
    // ── 右键消息菜单 ──
    function openMsgMenu(m, idx, px, py) {
        msgMenu.targetMsg = m
        msgMenu.targetIndex = idx
        msgMenu.popup(px, py)
    }

    // 对照原前端补齐：清空全部消息（后端同时清内存缓存 + 日志文件）
    function clearMessages() {
        api.send("clearMsgs", "/api/messages/clear", {})
    }

    function deleteMessage(m) {
        if (!m || !m.msg_id) return
        root.post("deleteMsg", "/api/messages/delete", { "msg_id": m.msg_id })
    }

    function removeMessageFromModel(mid) {
        if (!mid) return
        for (var i = msgModel.count - 1; i >= 0; i--) {
            if (root.parseMsg(msgModel.get(i).raw).msg_id === mid)
                msgModel.remove(i)
        }
    }

    function setQuote(m, idx) {
        root.quoteMsg = {
            "msg_id": m.msg_id || "",
            "sender": m.sender_name || m.sender_id || "?",
            "sender_id": m.sender_id || "",
            "text": m.content || (m.media_info ? "[" + (m.media_info.type || "媒体") + "]" : ""),
            "list_index": (typeof m.list_index === "number") ? m.list_index : idx
        }
        input.forceActiveFocus()
    }

    function insertAt(userId, nick) {
        if (!userId) return
        var cur = input.text
        input.text = cur + (cur.length > 0 && cur.charAt(cur.length - 1) !== " " ? " " : "")
                     + "@" + (nick || userId) + " "
        input.cursorPosition = input.text.length
        root.addAtTarget(userId, nick || userId)
        input.forceActiveFocus()
    }

    function addAtTarget(userId, nick) {
        for (var i = 0; i < root.atTargets.length; i++) {
            if (root.atTargets[i].user_id === userId) return
        }
        var arr = root.atTargets.slice()
        arr.push({ "user_id": userId, "display": nick })
        root.atTargets = arr
    }

    // 输入 @ 时显示成员候选：防抖 + 只切换 visible（不涉及焦点，避免死循环）
    function updateAtSuggest() {
        atDebounce.restart()
    }

    function doUpdateAtSuggest() {
        var hide = function () { if (atSuggest.opened) atSuggest.close() }

        if (root.members.length === 0) { hide(); return }
        var text = input.text
        var pos = input.cursorPosition
        var before = text.substring(0, pos)
        var at = before.lastIndexOf("@")
        if (at < 0) { hide(); return }
        var seg = before.substring(at + 1)
        if (seg.indexOf(" ") >= 0 || seg.indexOf("\n") >= 0) { hide(); return }

        var q = seg.toLowerCase()
        var items = []
        for (var i = 0; i < root.members.length && items.length < 15; i++) {
            var nm = root.members[i].nick_name || root.members[i].user_id || ""
            if (q === "" || nm.toLowerCase().indexOf(q) >= 0)
                items.push({ "user_id": root.members[i].user_id, "nick": nm })
        }
        if (items.length === 0) { hide(); return }

        atListModel.clear()
        for (var j = 0; j < items.length; j++)
            atListModel.append(items[j])
        if (!atSuggest.opened)
            atSuggest.open()
    }

    function pickAt(idx) {
        var it = atListModel.get(idx)
        var text = input.text
        var pos = input.cursorPosition
        var before = text.substring(0, pos)
        var at = before.lastIndexOf("@")
        if (at < 0) return
        var newText = text.substring(0, at + 1) + it.nick + " " + text.substring(pos)
        input.text = newText
        input.cursorPosition = Math.min(at + 1 + it.nick.length + 1, newText.length)
        root.addAtTarget(it.user_id, it.nick)
        atSuggest.close()
        input.forceActiveFocus()
    }

    // 把文本 + @目标 拆成后端 parts
    function buildParts(text, ats) {
        var parts = []
        var rest = text
        for (var i = 0; i < ats.length; i++) {
            var token = "@" + ats[i].display
            var idx = rest.indexOf(token)
            if (idx < 0) continue
            if (idx > 0) parts.push({ "text": rest.substring(0, idx) })
            parts.push({ "type": "at", "user_id": ats[i].user_id, "display": ats[i].display })
            rest = rest.substring(idx + token.length)
        }
        if (rest !== "") parts.push({ "text": rest })
        return parts
    }

    // ════════════════ 媒体队列 ════════════════
    function addMediaPaths(type, paths) {
        if (!paths || paths.length === 0) return
        var arr = root.mediaQueue.slice()
        var added = 0
        for (var i = 0; i < paths.length; i++) {
            var p = paths[i]
            if (!p || p === "") continue
            var sep = Math.max(p.lastIndexOf("/"), p.lastIndexOf("\\"))
            var nm = sep >= 0 ? p.substring(sep + 1) : p
            arr.push({ "type": type, "path": p, "name": nm })
            added++
        }
        root.mediaQueue = arr
        var label = type === "image" ? "图片" : (type === "video" ? "视频" : "文件")
        if (added > 0)
            showToast("已添加 " + added + " 个" + label + "，点“发送”开始上传", "info")
    }

    function removeMedia(index) {
        var arr = root.mediaQueue.slice()
        arr.splice(index, 1)
        root.mediaQueue = arr
    }

    // ════════════════ 发送流程 ════════════════
    function sendAll() {
        var t = input.text.trim()
        if (t === "" && root.mediaQueue.length === 0) return
        // 非元宝通道：直接按通道发送（QQ/微信没有元宝那套媒体队列/刷屏语义）
        if (root.currentChannel !== "yuanbao") {
            if (t !== "") {
                input.text = ""
                root.sendChannelText(t)
            }
            return
        }
        if (!api.connected) {
            showToast("Bot 未连接，请先连接", "error")
            return
        }
        if (root.uploadQueue.length > 0) return

        // 构造上传队列（媒体先发，文本后发）
        var q = []
        for (var i = 0; i < root.mediaQueue.length; i++) {
            var m = root.mediaQueue[i]
            q.push({
                "key": "upload",
                "url": m.type === "image" ? "/api/send-image" : "/api/send-file",
                "path": m.path,
                "name": m.name
            })
        }
        root.pendingSend = {
            "text": t,
            "quote": root.quoteMsg,
            "ats": root.atTargets.slice()
        }
        root.pendingText = t
        root.uploadQueue = q

        input.text = ""
        root.quoteMsg = null
        root.mediaQueue = []
        root.atTargets = []

        if (q.length === 0) {
            root.sendTextNow()
        } else {
            root.uploadNext()
        }
    }

    function uploadNext() {
        if (root.uploadQueue.length === 0) {
            root.sendTextNow()
            return
        }
        var it = root.uploadQueue[0]
        root.inFlight["upload"] = true
        api.upload("upload", it.url, it.path, root.currentGroup, "", "")
    }

    function afterUpload(data) {
        if (!root.uploadQueue || root.uploadQueue.length === 0) return
        var it = root.uploadQueue[0]
        var rest = root.uploadQueue.slice(1)
        root.uploadQueue = rest
        if (data && data.ok === false) {
            showToast("“" + it.name + "”发送失败：" + (data.error || ""), "error")
        }
        root.uploadNext()
    }

    function sendTextNow() {
        var p = root.pendingSend
        if (p === null) return
        var t = p.text

        if (t === "") {
            root.finishSend()
            return
        }

        var body = { "mode": "normal" }
        if (root.currentGroup)
            body["group_code"] = root.currentGroup

        // 高级：刷屏条数 / 间隔
        if (advCountBox.value > 1) {
            body["count"] = advCountBox.value
            body["interval"] = advIntervalBox.value
        }

        var url = "/api/send"
        if (p.quote !== null) {
            // 引用回复（后端该接口只支持纯文本）
            body["text"] = t
            body["ref_msg_id"] = p.quote.msg_id || ""
            if (typeof p.quote.list_index === "number")
                body["list_index"] = p.quote.list_index
            body["quote"] = {
                "sender_nickname": p.quote.sender || "",
                "sender_id": p.quote.sender_id || "",
                "desc": p.quote.text || ""
            }
            url = "/api/send-reply"
        } else if (p.ats.length > 0) {
            // @ 提及：用 parts（可混合文本与 @）
            body["parts"] = root.buildParts(t, p.ats)
            body["at_user"] = p.ats[0].user_id
            body["at_nickname"] = p.ats[0].display
        } else {
            body["text"] = t
        }

        root.inFlight["send"] = true
        api.send("send", url, body)
    }

    function finishSend() {
        root.pendingSend = null
        root.uploadQueue = []
        root.pendingText = ""
        Qt.callLater(root.refreshMessages)
    }

    function afterSend(data) {
        if (data && data.ok === false) {
            showToast(data.message || data.error || "发送失败", "error")
            // 文本发送失败：恢复到输入框
            if (root.pendingSend !== null && root.pendingSend.text !== "" && input.text.trim() === "")
                input.text = root.pendingSend.text
            root.pendingSend = null
            root.uploadQueue = []
            return
        }
        if (data && data.count)
            showToast("已发送 " + data.count + " 条", "success")
        root.finishSend()
    }

    function sendSticker(name) {
        if (!api.connected) {
            showToast("Bot 未连接，请先连接", "error")
            return
        }
        api.send("sendSticker", "/api/send-sticker", {
            "name": name,
            "group_code": root.currentGroup
        })
    }
}
