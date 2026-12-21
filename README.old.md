# obs-hht-source —— OBS 原生插件：HHT 白板文档源

把鸿合 HiteBoard Pro 的 `.hht` 白板文档直接当成 OBS 的**输入源**，在「来源」列表里出现为 **「HHT 白板文档」**，支持热键翻页。

不需要先把 `.hht` 转成图片，插件内部自己解包（ZipCrypto 口令已内置）、解析 XML、合成页面。

---

## 目录结构

```
obs-hht-source/
├── CMakeLists.txt
├── cmake/Findlibobs.cmake        # 找 libobs 的兜底模块
├── src/
│   ├── hht_core.hpp / .cpp       # .hht 解析 + 渲染核心（不依赖 libobs，可单独复用）
│   ├── png_decode.hpp / .cpp     # PNG 解码（读幻灯片帧）
│   ├── deck.hpp / .cpp           # 幻灯片帧序列（manifest.json + PNG）
│   ├── hht_cli.cpp               # 独立 CLI：.hht / .deck → PNG（也用于验证核心）
│   └── obs_hht_source.cpp        # OBS 插件层：source / 属性 / 双后端渲染
├── tools/make_deck.py            # 课件 → .deck 目录的转换脚本
├── tests/obs_stub/               # libobs 最小桩，用于无 libobs 时的语法检查
└── bin/hht_render-linux-x86_64   # 预编译的 Linux CLI
```


---

## 逐笔回放（笔迹 + 运镜）

插件有两种呈现方式，属性面板里切换：

| 呈现方式 | 说明 |
|---|---|
| 静态整页（翻页） | 整页一次性渲染，适合当"讲义背景"用 |
| 逐笔回放（笔迹 + 运镜） | 底图缓存 + 笔迹层每帧重绘 + 镜头推拉，按时间轴播放 |

回放相关属性：**回放速度 (%)**（10~400）、**循环播放**、**回放回到开头**。

### 时间轴是怎么来的

`.hht` 里两个文件各管一层，它们共用同一个时间基准：

- `.xml` 的 `HHSmoothStroke` 里有 `<Time Value="起点,增量,增量,…">`，**与 `XY` 的点严格一一对应**（43 条笔迹全部对齐），增量是 15~16 ms 的整数倍，也就是 64 Hz 采样。这是"笔迹层"。
- `.cnd`（`CommandPump`）里 151 条 `<Command>`，其中 53 条是镜头：`Slide_Translate` / `Slide_Translate_And_Scale`，带 `O`/`P`/`S`。这是"镜头层"。

原始录制的真实跨度是 **3.7 小时**（首镜头 29184069 ms → 末镜头 42538758 ms），但真正书写只有 43 笔、合计约 20 秒，中间全是讲解停顿。所以核心库做了**紧凑时间轴**：

- 笔迹内部按真实节奏（1:1）播放，笔与笔之间的停顿压到最多 260 ms
- 最后一笔结束后留 15 秒给镜头浏览
- 本示例文档压缩后总时长 **约 43 秒**

### 运镜的处理（重要，与原始数据不同）

`.cnd` 的 `O`/`P` 是 HiteBoard 自己的画布坐标，和页内坐标**不是同一套基准**——实测把 `O=-151, P=-623` 这类值直接当视口中心，内容会被整体推出画面（得到空白帧）。所以运镜是这样做的：

- **缩放档位**沿用 `.cnd` 里真实的 `S`（0.5 / 1.15 / 1.82 / 3.17 四档），但只相对页默认缩放做 0.85~1.35 倍的温和推拉
- **视口中心**改为跟随"当前正在书写的那一笔的均值点"，与页中心按 62:38 加权，既保留推拉感，又永远看得见内容
- 页与页之间靠 `.cnd` 的镜头命令切页（每页的第一条镜头会被替换成该页 `Transform` 反解出的默认视图）

> 换句话说：**笔迹是 1:1 还原的原始数据，运镜是按原始缩放档位重建的跟随式镜头**，不是逐帧复刻 HiteBoard 的录屏。

### 分层合成（插件里的性能设计）

回放时每帧重绘整页太慢，所以拆成两层：

- 底图（图片 + 文字）：`render_page_flat()` 每页只渲染一次，做成纹理缓存
- 笔迹层：`render_ink()` 每帧重绘，背景透明，按 40 ms 节流
- 两层用同一个 `FrameView`（页 + 视口中心 + 缩放）做矩阵变换后叠加

### CLI 验证

```bash
# 打印时间轴信息并出一帧
./hht_render doc.hht out --frame 8000

# 整段回放，每 500 ms 出一帧
./hht_render doc.hht out --anim 500 --width 1600 --height 1000
```


---

## 支持的课件格式

插件现在是一个**多格式课件源**，按路径类型自动分派：

| 路径 | 类型 | 播放方式 | 谁负责解析 |
|---|---|---|---|
| `xxx.hht` | 鸿合 HiteBoard 白板 | 逐笔书写 + 运镜 | 核心库自己解包解析 |
| `xxx.deck`（目录） | PowerPoint / 希沃白板等幻灯片 | 按页切换的时间轴 | 外部工具预转帧 |
| `xxx.pptx` 等原始文件 | —— | 先用 `tools/make_deck.py` 转成 `.deck` | LibreOffice |

### 为什么 PPT 要预转，而不是插件内直接渲染

`.pptx` 的版式还原（字体回退、图片裁切、SmartArt、母版继承）自研渲染器做不到可靠效果。做法是**离线一次性转换**：

```bash
# 依赖：LibreOffice（soffice 在 PATH 里）+ 推荐 pip install pymupdf
python3 tools/make_deck.py 讲课稿.pptx -o 讲课稿.deck --dpi 144 --ms 5000
```

得到：

```
讲课稿.deck/
├── manifest.json   {"title":…, "w":1921, "h":1080, "pages":[{"img":"001.png","ms":5000}, …]}
└── 001.png 002.png …（144 dpi 对应 16:9 的 1921×1080）
```

插件只读帧、按 `ms` 逐页推进，运行时**不依赖 LibreOffice**，显存只占 2 页（当前页 + 预取页）。

### 希沃白板（.enbx）

`.enbx` 是希沃白板 5 的私有容器（本质是 zip），页面由私有互动控件 + 动画描述构成，**没有公开的渲染规范**。`make_deck.py` 里做的是尽力兜底：解包后把内嵌图片素材按体积降序当作页输出。

这意味着：**纯图片拼的课件能还原，控件/动画/音频组成的课件只能拿到素材碎片**。要真正还原希沃课件，得上希沃自己的运行时（CEF + 人家私有插件），不在这个插件的能力边界内。

### CLI 两种模式

```bash
# 白板文档：逐笔 + 运镜
./hht_render doc.hht out --frame 12000

# 幻灯片 deck：按时间取页
./hht_render lesson.deck out --deck --frame 12000
./hht_render lesson.deck out --deck --anim 1000 --width 1280 --height 720
```


---

## 手机投屏怎么接（希沃授课助手 / 通用方案）

先给结论：**手机投屏不需要改这个插件**，它在 OBS 里是「另一个源」，和课件源并存于同一场景，叠在一起就是"课件 + 手机画面"的教学画面。

### 方案 A：抓希沃授课助手的 PC 端窗口（最省事，推荐）

希沃授课助手的**手机镜像是私有协议**（同一 WiFi 下扫码配对，自研编码），OBS 没法直接接收。但它的 PC 端就是个普通 Windows 窗口，所以：

1. PC 装希沃授课助手，手机 App 连上，画面出来
2. OBS → 来源 → **+ 窗口采集** → 选「希沃授课助手」
3. 采集方式选 `Windows 10 (1903 and up)`（BitBlt 对这类播放器常抓黑屏，新版方法走 WGC 更稳）
4. 勾掉「捕获光标」可避免鼠标残影

延迟基本等于希沃自己的延迟（局域网通常 100~200 ms），零额外开销。

### 方案 B：不装希沃，自己搭一条低延迟通道

| 通道 | 手机端要什么 | 延迟 | OBS 怎么收 |
|---|---|---|---|
| **scrcpy**（ADB 镜像） | 开 USB 调试 / 无线调试 | 35~70 ms | 窗口采集 scrcpy 窗口 |
| **IP Webcam / MJPEG** | 装个 App，浏览器能开 `http://手机IP:8080/video` | 150~300 ms | 来源 → **媒体源**，URL 填 MJPEG 地址 |
| **RTMP / SRT 推流** | Termux 里 `ffmpeg -f ... -listen 1` 或推流 App | 200~500 ms | 来源 → 媒体源 |

> scrcpy 那条最适合你：`scrcpy --max-size 1280 --max-fps 30 --no-audio`，窗口不显示标题栏后直接窗口采集，延迟比希沃还低，而且能顺手用 ADB 控制手机。

### 方案 C：插件直收（已实现，源类型「手机投屏（网络流）」）

不经过任何厂商 PC 客户端，手机把画面推给插件自己收。`src/obs_net_source.cpp` 已注册为独立源类型。

支持的地址：

| 地址写法 | 用途 |
|---|---|
| `udp://0.0.0.0:9999` | 手机推 UDP-TS（最省事） |
| `tcp://0.0.0.0:9999?listen=1` | 插件当服务端，手机连过来 |
| `http://手机IP:8080/video` | MJPEG（IP Webcam 之类） |
| `rtmp://` `rtsp://` | 标准流 |

手机端推流（Termux，需装 ffmpeg）：

```bash
screenrecord --output-format=h264 --time-limit 180 - \
  | ffmpeg -f h264 -i - -c copy -f mpegts udp://电脑IP:9999
```

已在本机实测通过的形态：MPEG-TS/TCP、MPEG-TS/UDP、裸 H.264/TCP（720×1280 竖屏），另有一个不依赖 libobs 的线程化等价验证程序（`--net` 抓帧 + 双缓冲消费）。

注意：这个源收的是**通用流**，不是希沃私有协议。希沃授课助手手机端只跟它自己的 PC 端握手，要直收它的画面需要先拿到一次真实连接的抓包或 PC 端程序，才能复刻握手。

---

## 编译

### 1. 只编 CLI（任何有 g++/cmake/zlib 的机器）

```bash
cmake -S . -B build -DHHT_BUILD_PLUGIN=OFF -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
./build/hht_render your.hht out --mode view
```

### 2. 编 OBS 插件（Linux）

```bash
sudo apt install libobs-dev libfreetype-dev zlib1g-dev cmake g++
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
sudo cmake --install build          # 装到 /usr/lib/obs-plugins
```

### 3. 编 OBS 插件（Windows）

Windows 上 OBS 的插件一般随 OBS 源码树一起构建，把本目录放到：

```
obs-studio/plugins/obs-hht-source/
```

然后在 `obs-studio/plugins/CMakeLists.txt` 末尾加一行：

```cmake
add_obs_plugin(obs-hht-source PLATFORMS WINDOWS)
```

接着按 OBS 官方文档用 CMake 构建整个 obs-studio（需要 Qt、FFmpeg 等依赖，官方 `CI/windows` 脚本里有完整依赖清单）。产物是 `obs-hht-source.dll`，连同 `data/obs-plugins/obs-hht-source/` 一起丢进 OBS 安装目录。

如果你只想快速在 Windows 上编出 DLL，也可以用 MSYS2 + 预先编译好的 libobs 头/库，路径用 `-DOBS_ROOT=...` 指过去。

### 4. 只想检查插件代码有没有写错（不需要 libobs）

```bash
g++ -std=c++17 -fsyntax-only -Itests/obs_stub -Isrc src/obs_hht_source.cpp
```

`tests/obs_stub/` 里是 libobs 的最小桩（`obs-module.h`、`graphics/graphics.h`），只用于类型检查，不参与运行。

---

## 使用

1. OBS → 来源 → **+** → 选 **「HHT 白板文档」**
2. 在属性里点「白板文档 (.hht)」选文件
3. 设「构图模式」：
   - **自动**（默认）：内容超出画布 60% 时退回自适应铺满
   - **作者视图**：按文档里的 `Slide@Transform` 还原作者所见
   - **自适应铺满**：内容包围盒铺满画面
4. 设「页码」（从 1 开始）
5. 在 OBS 的 **设置 → 热键** 里给这个源绑键：
   - `HHT.NextPage` 下一页
   - `HHT.PrevPage` 上一页
   - `HHT.FirstPage` 首页
   - `HHT.LastPage` 末页

改文件后点「重新加载」即时生效，不用重启 OBS。

---

## 实现要点

- **ZipCrypto**：HiteBoard 3.0.2 内置固定口令；解 12 字节头时**用明文更新密钥状态机**（用密钥流字节更新会得到全假阴性，这是早期踩过的坑）。
- **页面结构**：`<WorkSpace>` → 多个 `<Slide>`，每页含 `HHImagePic`（BMP 素材）、`HHTextBoard`（文字）、`HHSmoothStroke`（手写笔迹）。
- **笔迹**：`XY Value` 首个是起点，之后是 `dx,dy` 增量对，累加后用 `Bound` 校验（43/43 条落盒内）；Chaikin 两次细分平滑；按 RGB(105,105,110)、α=150 半透明绘制。
- **时间轴**：每条 `HHSmoothStroke` 另带 `<Time Value="起点毫秒,增量,增量,…">`，**与 XY 点数严格一一对应**（实测 43/43 条对齐，增量以 15/16 ms 为主 = 64 Hz 采样）。用它可做逐笔回放。
- **压缩播放**：真实时间轴跨度可达 25 分钟（大量讲解停顿），回放时按「保留笔内节奏、笔间固定 400 ms」压缩，一页约 30 秒。
- **.cnd 未使用**：命令流记录的是创作过程（`Item_Translate_And_Clone` 等），XML 存的是最终状态，回放反而会重复。
- **纹理**：BMP 走自研解码（8/24/32bpp、BI_RGB / BI_BITFIELDS），缩放用双线性。

## 已知限制

- `BrushType` 0/1（普通纯色笔）未实测，当前统一按半透明灰笔绘制；`set_texture_strokes(true)` 可切到笔刷纹理调制模式
- 元素旋转（`Transform` 的 b 分量非 0）未处理
- 文字层只渲染 `TextContent` 纯文本，不解析 RTF 的字体/字号/颜色；**没找到 FreeType 或中文字体时会跳过文字层**
- 笔迹绝对构图依赖 `OnlyItemTransformMatrix` 语义推断，与 HiteBoard 屏幕像素可能有整体偏移
- 每页按整屏尺寸（如 2560×1600）预渲染成纹理，4 页约 64 MB 显存
- 回放目前只在 CLI 侧可用（`--time <ms>` 输出该时刻的帧）；OBS 插件里的实时回放尚未接
