# aiView 手机实时查看 · v3.2.0

手机和树莓派连接同一受信任的局域网后，在手机浏览器登录即可看门前实况、切换全屏、截取当前帧。无需安装 App。截图仅在手机端保存。网页没有开锁、录像、修改门锁配置或查看历史报警的接口。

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

保持门锁程序运行，另开一个终端启动查看服务。

```sh
mobile/.venv/bin/python mobile/server.py serve
```

示例地址为 `https://192.168.1.50:8443/`。在手机输入实际的 HTTPS 地址，无需输入 `/24`。用查看密码登录，画面标明“直播中”后即可截图。浏览器不支持原生全屏时，画面会在网页内铺满可用区域。在截图预览中下载 JPEG 或长按图片保存。离开页面会停止接收并清空实时画面。返回时会重新校验登录状态。点“退出登录”可立即撤销当前会话。会话自登录起 30 分钟失效，服务重启也会清除会话。

按 Ctrl+C 仅停止网页服务，不影响门锁。下次只需再次运行 `serve`。服务默认不随系统启动。

## 连接与资源限制

- 保持门锁端 `TEAM12_VIDEO_BIND=127.0.0.1` 的默认值，兼容同机 Qt、OpenCV 及时间戳模式。无需转发 5557 或 5558。手机只访问 TCP 8443。若系统有防火墙，只为目标局域网开放此端口。不要将任一端口映射至公网。
- 若原来在隔离测试网使用另一台电脑上的 aiView，且发布端**已**绑定到这台树莓派的同一局域网地址，可给 `serve` 加 `--lan-publisher`。此选项只改变服务的订阅目标。原始 ZeroMQ 端口没有认证，请勿为手机观看而开启它。
- 网页通过 HTTPS 加载，登录后使用同源 WSS 接收 640 × 480 JPEG。服务校验 Host、Origin、连接来源和会话。每个地址一分钟最多 5 次失败登录，全局最多 30 次。每次只处理一个密码验证。
- 同时允许 4 路连接。所有手机共享一个按需启动的订阅和 JPEG 编码器。每个客户端同一时间最多有一帧待确认。慢客户端跳至最新帧，5 秒未确认会断开。最后一台手机离开后释放订阅。
- 支持 compact、legacy、timed 和压力标记包。无新画面约 1.5 秒后停止供帧，浏览器在 2 秒未更新时清屏。带压力标记的包会暂停画面，收到新的正常帧后恢复。原有报警抓拍通道不变。
- 默认上限 20 FPS，JPEG 质量 80。可用 `serve --fps 15 --quality 70` 降低负载。支持 1–30 FPS 和质量 1–95。实际帧率受摄像头、处理器和 Wi-Fi 影响。

## 排查

| 现象 | 检查方法 |
| --- | --- |
| 手机无法打开 | 确认服务在运行、地址和前缀正确、手机在同一子网，路由器未启用访客隔离或客户端隔离。检查防火墙和手机浏览器的局域网权限。 |
| 已登录但摄像头离线 | 检查门锁进程、摄像头及原有 aiView。确认发布端绑定地址与订阅目标一致。恢复供帧后无需刷新。 |
| 登录后不断重连 | 检查浏览器是否允许 Cookie、WSS 和本地网络，确认连接数未超过 4 路。 |
| 更换 IP、忘记密码、证书到期 | 证书有效期约一年。停止旧服务，用全新的配置目录重新配对，移除手机上旧的信任证书。 |
| 停用此功能 | 停止服务，从手机移除对应信任证书。门锁、Qt 预览与本地识别可以继续使用。 |

另建配置的命令示例。全局参数 `--state` 放在子命令前。

```sh
mobile/.venv/bin/python mobile/server.py --state ~/.config/team12-viewer-2 init --lan 192.168.1.51/24
mobile/.venv/bin/python mobile/server.py --state ~/.config/team12-viewer-2 serve
```

## 无硬件测试

协议测试使用临时证书、真实本机 TLS、WebSocket 和 ZeroMQ。可选的浏览器测试建议在有图形库的开发机上运行，门锁服务无需安装 Playwright。以下命令从项目根目录开始，使用已安装上述依赖的 Python 环境。如果 Linux 缺少浏览器依赖，可在开发机上把安装命令改为 `playwright install --with-deps chromium webkit`，系统包安装需要管理员权限。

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
