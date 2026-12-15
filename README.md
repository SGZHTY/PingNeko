# PingNeko

趴在 Windows 任务栏上的轻量级**双通道实时网速与延迟监控小猫**（纯 C++17 + Win32 原生编写，单文件 ~1 MB，零外部依赖）。

与只看物理网卡总流量的常规网速插件不同，**PingNeko** 在同一块极简双行组件中**同时展示**：
- **`NET`（物理网络 / 热点总网速 + 直连延迟）**：直接读取 Windows PDH 性能计数器，自动追踪活跃物理网卡（Wi-Fi / 以太网 / iPhone USB 共享热点等，排除虚拟 TUN 网卡避免双倍计数，且兼容部分网卡在 `GetIfTable` 下读数为 0 的驱动问题）。
- **`VPN`（代理通道单独网速 + 过梯子延迟）**：独立统计代理核心（`mihomo` / `clash` / `sing-box` / `v2ray` / `xray` 等）的实时吞吐与当前系统代理延迟。

网页卡顿时，扫一眼任务栏即可立刻区分是**底层热点/宽带波动**还是**代理节点拥塞**。

---

## 核心特性

- **任务栏 ⇄ 悬浮窗丝滑切换**
  - 默认自动停靠在任务栏空白区域（Win11 居中任务栏自动停靠左侧并避让天气小组件；左对齐任务栏自动停靠托盘左侧），透明融合系统深浅色任务栏。
  - **在任务栏内左右拖动**可自由微调水平位置。
  - **按住向上拖出任务栏**瞬间切换为圆角半透明桌面悬浮窗。
  - **将悬浮窗拖回任务栏区域**触发蓝色吸附高亮，松手自动嵌回任务栏。
- **三级代理网速采集引擎**
  | 优先级 | 采集引擎 | 权限/配置要求 | 特点 |
  | :---: | :--- | :--- | :--- |
  | 1 | **Clash / Mihomo API** (`/traffic`) | 在 `config.ini` 填写 `clash_api_url` | 零权限、精准分离代理 `↓ 下载` / `↑ 上传` |
  | 2 | **ETW 内核网络追踪** (`Microsoft-Windows-Kernel-Network`) | 以管理员身份运行 | 支持所有代理核心、剔除 `127.0.0.1` 回环、精准分离 `↓` / `↑` |
  | 3 | **零权限进程 IO 引擎** (`GetProcessIoCounters`) | 开箱即用（默认） | 无需管理员权限、无需配置 API，读取 Winsock/AFD `OtherTransferCount` 实时展示代理转发吞吐 `⇄` |
- **双通道低流量实时延迟指示**
  - 后台低频轻探直连 TCP RTT 与当前系统代理 HTTP 204 RTT，以绿 / 黄 / 红状态点直观呈现。
- **双击弹出实时动态折线图（后台常驻记录历史）**
  - 程序启动后即在后台每秒写入环形历史缓存（保留最近 **10 分钟**），**随时双击即可立刻查看过去一段时间的完整网速与延迟曲线**，并持续实时滚动更新。
  - 上图对比 `NET ↓ / ↑` 与 `VPN` 网速曲线（含渐变填充与峰值显示），下图对比 `直连` vs `梯子` 延迟走势，支持 `1分 / 3分 / 10分` 窗口切换、鼠标悬停十字线回看任意秒历史数据，右上角与右键菜单仍保留「一键对比测速」。
- **极致轻量与高 DPI 适配**
  - 原生 C++17 + Win32 + GDI+ 逐像素抗锯齿渲染，支持 Per-Monitor-V2 高 DPI，静态编译后单文件约 `1 MB`，仅依赖 Windows 内置系统 DLL。

---

## 关于这只小猫

M3 太可爱了，就做了只放旁边，可随实时网络状态自动换色换表情（右键可开关）：

- **待机**：低网速且延迟正常
- **蓄力**：网速 `≥ 150 KB/s`
- **哈气**：网速 `≥ 1 MB/s` 或单击小猫
- **卡顿**：直连延迟 `≥ 150 ms` 或代理延迟 `≥ 350 ms`
- **断网**：直连或代理探测超时

---

## 交互说明

- **单击小猫**：哈气
- **双击组件**：打开 / 隐藏实时历史折线图（后台持续记录最近 10 分钟）
- **左键拖动**：任务栏内左右调位置，拖出任务栏变桌面悬浮窗，拖回任务栏自动嵌回

*(更多设置如切换模式、一键对比测速、选网卡、管理员重启启用 ETW、开机自启均在右键菜单 / 托盘图标中。)*

---

## 从源码编译

### 环境要求
- Windows 10 / Windows 11 (x64)
- CMake >= 3.20
- MinGW-w64 (GCC 11+) 或 Visual Studio (MSVC)

### MinGW-w64 编译（生成零外部 DLL 依赖单文件）
```powershell
cmake -S . -B build -G "MinGW Makefiles" -DCMAKE_BUILD_TYPE=Release
cmake --build build -j 8
```
产物位于 `build/PingNeko.exe`。

### MSVC 编译
```powershell
cmake -S . -B build -A x64
cmake --build build --config Release
```

---

## 配置说明 (`config.ini`)

首次运行会在 `PingNeko.exe` 同文件夹内自动生成 `config.ini`（纯绿色便携、不写 `%APPDATA%`，删掉整个文件夹即彻底卸载零残留），修改后右键点击「重新加载配置」生效：

```ini
[PingNeko]
mode=taskbar                  ; taskbar 或 floating
taskbar_anchor=auto           ; auto / left / right
taskbar_offset_x=-1           ; -1 为自动智能偏移；>=0 为距停靠边缘的逻辑像素(DIP)
float_x=-1
float_y=-1
lock_position=0               ; 1 = 锁定位置防止误拖
show_latency=1                ; 1 = 显示直连与代理实时延迟
show_neko=1                   ; 1 = 显示左侧矢量小猫与哈气动画
float_topmost=1               ; 1 = 悬浮窗总在最前
hide_on_fullscreen=1          ; 1 = 全屏应用/游戏时自动隐藏任务栏挂件
opacity_percent=88            ; 悬浮窗背景透明度 (50..100)
probe_interval_sec=4          ; 延迟探测周期（秒）
selected_nic=AUTO             ; AUTO = 自动汇总全部活跃物理网卡；或填具体网卡名
clash_api_url=                ; 可选，如 http://127.0.0.1:9090
clash_api_secret=             ; 可选，Clash API Secret
proxy_processes=mihomo,clash,sing-box,v2ray,xray,hysteria,tuic,naive,ss-local,trojan,flclash,verge-mihomo
direct_probe_host=223.5.5.5
direct_probe_port=443
proxy_probe_url=http://www.gstatic.com/generate_204
```

---

## 目录结构

```text
PingNeko/
├── CMakeLists.txt
├── LICENSE
├── README.md
├── resources/
│   ├── app.manifest          # Per-Monitor-V2 DPI 感知清单
│   └── app.rc                # 版本信息与资源脚本
└── src/
    ├── main.cpp              # 入口、单实例保护、GDI+/Winsock 初始化
    ├── config.h / .cpp       # INI 配置读写与开机自启管理
    ├── net_monitor.h / .cpp  # PDH 物理网卡实时监控（自动热发现与虚拟网卡过滤）
    ├── proxy_monitor.h/.cpp  # 三级代理网速引擎（Clash API / ETW / ProcessIoCounters）
    ├── latency_probe.h/.cpp  # 双通道轻量延迟探测与一键对比测速
    ├── taskbar_dock.h / .cpp # Win10/Win11 任务栏探测、主题感应、避让与全屏检测
    ├── history_buffer.h      # 后台持续 10 分钟 1Hz 环形历史缓存
    ├── graph_window.h / .cpp # 双缓冲高 DPI 实时双折线图弹窗（网速 + 延迟 + 悬停十字线）
    ├── neko_renderer.h/.cpp  # 矢量小猫表情状态机与哈气特效渲染引擎
    └── overlay_window.h/.cpp # 分层透明渲染、拖拽无缝切换、托盘与右键菜单
```

---

## License

[GNU GPL v3.0](LICENSE)
