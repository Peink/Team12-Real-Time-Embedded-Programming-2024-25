# aiView 手机实时查看与报警 · v3.2.1

手机和树莓派连接同一受信任的局域网后，可用浏览器登录、看直播、切换全屏和截取当前帧。启用报警后，可按时间查看抓拍、点开大图并下载。无需安装原生 App。手动截图只保存在手机端，自动报警照片保存在树莓派上。网页不提供开锁、录像或修改门锁配置的接口。

## 从 v3.2.0 升级

1. 保留原来的配置目录、查看密码和证书。先按[设备构建指南](../README.md#linux-device-build)重新构建并一同更新门锁主程序及全部模块。新版本增加了验证结果回调，请勿混用新旧二进制。旧发布端能提供直播和近距离抓拍，但不会报告密码和指纹验证结果。
2. 在项目根目录执行 `mobile/.venv/bin/python -m pip install -r mobile/requirements.txt`。已有配置无需重新 `init`。
3. 以同一 Linux 用户运行门锁和查看服务。下面三种启动方式任选其一。更换方式前先停止旧的查看服务。

| 启动命令 | 手机功能 |
| --- | --- |
| `mobile/.venv/bin/python mobile/server.py serve` | 沿用直播、全屏和手动截图，不新增报警存储 |
| `mobile/.venv/bin/python mobile/server.py serve --alerts` | 增加本地记录、自动抓拍和前台提醒，局域网内可用 |
| `mobile/.venv/bin/python mobile/server.py serve --push-contact mailto:admin@example.org` | 包含上行功能，并允许手机订阅后台推送。请将示例替换为维护者的联系邮箱 |

### 报警规则和查看方式

- **近距离报警**沿用门锁原有抓拍指令。手机服务独立接收本机 5557、5558 的视频和命令，即使无人观看也可抓拍。根据帧编号和有效期匹配照片。发布端未发出命令时不会生成这类记录。
- **异常开锁尝试**按密码和指纹分别计数。60 秒内同类验证连续失败 3 次产生一次提醒，成功清除该类累计，触发后同类冷却 60 秒。只计入正常开锁时完整密码错误或传感器明确报告指纹未匹配。管理操作、取消、输入格式错误、设备超时、手机登录失败均不计入。提醒不能判断锁舌或门是否打开。
- 登录后在直播下方查看最新 10 条，点“查看更早记录”翻页，点照片放大、下载或长按保存。异常验证选取最近 1 秒内的画面。目标帧过期或缺失时显示“无抓拍”。前台经同源 HTTPS 事件流实时提醒，断线后自动补拉历史。
- 树莓派在私有配置目录 `alerts.sqlite3` 内保存最多 100 条记录，超过 7 天的记录不可再读取。启动报警、写入事件和空闲期间每小时清理过期项。停用报警期间不新增记录，也不在后台执行清理。服务重启保留历史和订阅，清空登录会话、失败计数和冷却状态。请限制配置目录为本人可读写（0700），不要共享数据库、密钥或整个目录。
- 门锁通过本机 Unix 数据报发送 `pin_ok`、`pin_fail`、`finger_ok`、`finger_fail`，不发送 PIN、指纹数据或匹配编号。默认套接字为 `$HOME/.config/team12-viewer/device.sock`。若查看端使用自定义 `--state`，启动门锁前设置 `export TEAM12_ALERT_SOCKET="/绝对路径/配置目录/device.sock"`，路径最多 107 字节。设为空字符串可停用此上报。接收端停机、队列已满时事件可能丢失，不阻塞门锁、不事后补发。

### 订阅后台通知

启动带 `--push-contact` 的服务后，使用已信任的 HTTPS 地址登录，点“开启推送”并允许系统通知。联系地址供推送服务识别维护者，系统不会给这个地址发邮件。iPhone 或 iPad 需使用 16.4 或更高版本，先在 Safari 中“添加到主屏幕”，从主屏幕打开再授权。参见 [WebKit 说明](https://webkit.org/blog/13878/web-push-for-web-apps-on-ios-and-ipados/)及 [MDN 订阅说明](https://developer.mozilla.org/en-US/docs/Web/API/PushManager/subscribe)。

仅连续开锁验证失败会触发后台通知。树莓派和手机需要联网，并能访问浏览器的推送服务。服务端仅允许 Google FCM、Mozilla 和 Apple 对应的 HTTPS 推送地址。VAPID 私钥 `push.key` 留在配置目录。加密内容仅含类别、次数与时间，通知不带照片、链接或凭据。回到同一局域网后点通知可打开记录，登录过期仍需重新验证。

浏览器关闭、查看会话自然过期后仍可收通知。点击“关闭推送”或“退出登录”撤销本机订阅。最多支持 16 个订阅，推送服务返回 404 或 410 时清理失效项。浏览器未授权、推送服务不可用或离线过久可能收不到系统通知。网络恢复后可登录查看本地历史。请勿把查看端口或 ZeroMQ 端口映射到公网。

## 在树莓派上启用

准备 Raspberry Pi OS、Python 3.11 或更新版本和正在运行的 [Team 12 门锁程序](../README.md#linux-device-build)。以下命令从项目根目录运行。先在路由器中为树莓派保留一个局域网地址，确认树莓派和手机的时间准确。服务只绑定你指定的 IPv4 地址，只接受该子网内的连接。它无法辨别同一子网的有线和无线客户端。

### 1. 安装独立环境

```sh
sudo apt-get install -y python3-venv
python3 -m venv mobile/.venv
mobile/.venv/bin/python -m pip install -r mobile/requirements.txt
ip -o -4 addr show dev wlan0 scope global
```

最后一条命令会显示树莓派地址和前缀长度。如果无线网卡名称不同，用 `ip -br -4 addr` 查询。如果门锁经网线连接家用路由器，使用与手机在同一子网的有线地址。不要选公网、VPN、容器或回环地址。

### 2. 首次配对

将以下示例 `192.168.1.50/24` 换成上一步查到的实际地址和前缀。以普通用户身份运行。

```sh
mobile/.venv/bin/python mobile/server.py init --lan 192.168.1.50/24
```

按提示设置 12 到 128 个字符的独立查看密码，请勿复用开锁 PIN。程序在 `~/.config/team12-viewer/` 内生成加盐 scrypt 验证值、服务器证书、私钥和手机信任证书。初始化拒绝覆盖已有目录。

**只把 `viewer-ca.crt` 传到手机。** 用可信的本地方式传输，例如 USB 或已验证的文件传输连接。核对终端输出的 SHA-256 证书指纹。安装根证书会改变手机的信任设置，只安装你亲自在本机生成且已核对的证书。签发用的 CA 私钥只在初始化期间存在于内存。不得共享 `server.key`、`viewer.json` 或整个配置目录。

- **iPhone** 安装证书描述文件后，在“设置 → 通用 → 关于本机 → 证书信任设置”中为对应的 Team 12 Viewer 证书开启完全信任。参阅 [Apple 操作说明](https://support.apple.com/en-us/102390)。
- **Android** 在设置中搜索“安装证书”，选择 CA 证书，选取 `viewer-ca.crt`。菜单因厂商而异。使用信任本机证书的浏览器。受管理的手机可能不允许安装。
- 可在树莓派重新查看指纹。运行 `openssl x509 -in ~/.config/team12-viewer/viewer-ca.crt -noout -fingerprint -sha256`。若手机提示证书不受信任或地址不符，先检查证书、IP 和日期，勿忽略警告或输入密码。

### 3. 开始观看

保持门锁程序运行，另开一个终端启动查看服务。以下命令启用本地报警记录。需要其他模式时使用上方表格中的启动命令。

```sh
mobile/.venv/bin/python mobile/server.py serve --alerts
```

示例地址为 `https://192.168.1.50:8443/`。在手机输入实际的 HTTPS 地址，无需输入 `/24`。用查看密码登录，画面标明“直播中”后即可截图。浏览器不支持原生全屏时，画面会在网页内铺满可用区域。在截图预览中下载 JPEG 或长按图片保存。离开页面会停止接收并清空实时画面。返回时会重新校验登录状态。点“退出登录”可立即撤销当前会话。会话自登录起 30 分钟失效，服务重启也会清除会话。

按 Ctrl+C 停止网页服务与报警接收，不影响门锁本身。下次使用相同启动参数再次运行。服务默认不随系统启动。

## 连接与资源限制

- 保持门锁端 `TEAM12_VIDEO_BIND=127.0.0.1` 的默认值，兼容同机 Qt、OpenCV 及时间戳模式。无需转发 5557 或 5558。手机只访问 TCP 8443。若系统有防火墙，只为目标局域网开放此端口。不要将任一端口映射至公网。
- 若原来在隔离测试网使用另一台电脑上的 aiView，且发布端**已**绑定到这台树莓派的同一局域网地址，可给 `serve` 加 `--lan-publisher`。此选项只改变服务的订阅目标。原始 ZeroMQ 端口没有认证，请勿为手机观看而开启它。
- 网页通过 HTTPS 加载，登录后使用同源 WSS 接收 640 × 480 JPEG。服务校验 Host、Origin、连接来源和会话。每个地址一分钟最多 5 次失败登录，全局最多 30 次。每次只处理一个密码验证。
- 同时允许 4 路直播。所有手机共享一个按需启动的直播订阅和 JPEG 编码器。每个客户端同一时间最多有一帧待确认。慢客户端跳至最新帧，5 秒未确认会断开。最后一台手机离开后释放直播订阅。
- 开启报警后额外保持一个本机视频订阅和一个抓拍命令订阅。最近两帧在内存中短暂保留，只有报警时才额外编码 JPEG。640 × 480 compact 格式在 30 FPS 时每秒约增加 27.65 MB 的本机 RGB 数据传输，不会将原始画面推送到手机或外网。
- 支持 compact、legacy、timed 和压力标记包。无新画面约 1.5 秒后停止供帧，浏览器在 2 秒未更新时清屏。带压力标记的包会暂停画面，收到新的正常帧后恢复。原有报警抓拍通道不变。
- 默认上限 20 FPS，JPEG 质量 80。可用 `serve --fps 15 --quality 70` 降低负载。支持 1–30 FPS 和质量 1–95。实际帧率受摄像头、处理器和 Wi-Fi 影响。

## 排查

| 现象 | 检查方法 |
| --- | --- |
| 手机无法打开 | 确认服务在运行、地址和前缀正确、手机在同一子网，路由器未启用访客隔离或客户端隔离。检查防火墙和手机浏览器的局域网权限。 |
| 已登录但摄像头离线 | 检查门锁进程、摄像头及原有 aiView。确认发布端绑定地址与订阅目标一致。恢复供帧后无需刷新。 |
| 登录后不断重连 | 检查浏览器是否允许 Cookie、WSS 和本地网络，确认连接数未超过 4 路。 |
| 有直播但没有异常提醒 | 检查是否一并升级门锁主程序及模块，是否已启用报警，两进程用户与套接字路径是否相同。单次密码错误不会触发提醒。 |
| 有报警记录但没有系统通知 | 检查启动参数、通知权限、联网和系统专注模式。iPhone 从主屏幕打开。更换推送密钥或证书后重新订阅。 |
| 更换 IP、忘记密码、证书到期 | 证书有效期约一年。停止旧服务，用全新的配置目录重新配对，移除手机上旧的信任证书。 |
| 停用此功能 | 停止服务，从手机移除对应信任证书。门锁、Qt 预览与本地识别可以继续使用。 |

另建配置的命令示例。全局参数 `--state` 放在子命令前。

```sh
mobile/.venv/bin/python mobile/server.py --state ~/.config/team12-viewer-2 init --lan 192.168.1.51/24
mobile/.venv/bin/python mobile/server.py --state ~/.config/team12-viewer-2 serve
```

## 无硬件测试

协议测试使用临时证书、真实本机 TLS、WebSocket、SSE 和 ZeroMQ，模拟推送服务，不会发送外部通知。Linux 上先执行 `make -C mutex test`，再为下方的单元测试命令设置 `TEAM12_TEST_NOTIFIER=../mutex/build/tests/unlock_events_test`，可额外覆盖 C++ 到 Python 的本机数据报。可选的浏览器测试建议在有图形库的开发机上运行，门锁服务无需安装 Playwright。以下命令从项目根目录开始，使用已安装上述依赖的 Python 环境。如果 Linux 缺少浏览器依赖，可在开发机上把安装命令改为 `playwright install --with-deps chromium webkit`，系统包安装需要管理员权限。

```sh
cd mobile
.venv/bin/python -m unittest discover -v
.venv/bin/python -m pip install playwright
.venv/bin/python -m playwright install chromium webkit
.venv/bin/python check_browser.py chromium
.venv/bin/python check_browser.py webkit
```

浏览器用临时配置和合成的 30 FPS 图像。测试可加 `--out` 指定仓库外的输出目录。它读取浏览器画布里的帧编号，从本机发布时刻计算到画布绘制调用的间隔。临时浏览器上下文跳过测试证书信任提示，另由 HTTPS 客户端测试校验证书链及 IP。不会修改系统信任设置。该时间不含真实传感器、无线网络与手机屏幕刷新延迟。上线前请用真实手机检查正常开锁、按键响应、抓拍、离线恢复和长时间观看时的温度与负载。

GitHub Actions 在 x86-64 上另用 Chromium 做 5 组配对回放。每组交替安排无人观看和一部模拟手机观看，始终保持同一个发布者、HTTPS 服务与浏览器运行。每轮预热 1 秒后输入 25 次，间隔 200 毫秒。下载 `mobile-browser-results` 可查看 `idle_*.csv`、`live_*.csv` 和观看期间的 `frames_*.csv`。已有本机构建的 `replay_after` 时，可在上述 Chromium 命令后加 `--keypad-replay ../mutex/build/arm/bench/replay_after --out /tmp/team12-viewer-test` 复测。
