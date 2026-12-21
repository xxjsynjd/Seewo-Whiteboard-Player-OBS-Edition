# Seewo Whiteboard Player · OBS Edition

**obs-hht-source** —— OBS原生希沃白板课件播放源(v1.2.0)

> 把希沃白板课件放进OBS直接播：整页画面、页内音视频、页面转场、对象动画，全部离线解码，
> 不开希沃电脑端、不走官方投屏中转、不用浏览器源。

把白板/课件文件直接当成OBS的 **输入源** ，在「来源」里出现为 **「HHT白板文档」** ；另带一个
 **「手机投屏(网络流)」** 源。全程离线解码，不经过任何厂商客户端。

| 源 id | 显示名 | 用途 |
|---|---|---|
| `hht_whiteboard_source` | HHT白板文档 | `.hht`/`.deck`/`.enbx` 课件播放 |
| `net_mirror_source` | 手机投屏(网络流) | ffmpeg拉流(tcp/rtmp/http…)→ 纹理 |
| `seewolink_mirror_source` | 希沃授课助手投屏 | 见姊妹工程 `obs-seewolink-source` |

---

## 支持的课件格式

| 格式 | 处理方式 |
|---|---|
| `.hht` | 鸿合HiteBoard Pro白板文档，插件内部解包(ZipCrypto，口令内置)、解析 XML、合成笔迹与运镜，支持逐笔回放 |
| `.deck` | 预转帧目录(manifest.json+PNG)，由`tools/make_deck.py`从PPTX等转换 |
| `.enbx` | 希沃白板课件，明文ZIP(全部条目store)，直接取`SlideThumbnails/Slide_N.png`当整页帧 |

### .enbx的页内音视频(v1.1.0新增)

希沃把每页预先渲染成PNG，但音频/视频是独立资源。本插件会：

1. 解析`Board.xml`的`SlideWidth/SlideHeight`与页序；
2. 解析每页`Slides/Slide_N.xml`里的`<Video>`/`<Audio>`：`Source`(`id://hash`)、`X/Y/Width/Height`、
   `ClipStart`、`Volume`、`ElementBehavior/IsAutoPlay`、`IsLoopPlay`；
3. 用`Reference.xml`把资源抽到`$HOME/.cache/obs-hht/enbx_<stem>_<size>/`(大小一致就跳过，避免每次重写20 MB)；
4. 视频：`ffmpeg -re -ss -t -vf "fps=N,scale=W:H" -pix_fmt rgba -f rawvideo -`子进程解码，
   解码线程双缓冲最新帧，渲染时在整页图之上按元素矩形贴纹理；
5. 音频：`ffmpeg -f f32le -ac 2 -ar 48000`每1024帧回调`obs_source_output_audio`推流；
6. **自动播放跟随课件**：`IsAutoPlay=false`的素材起播即 `SIGSTOP`，时间轴停在 0:00，
   控制条显示▶，等用户点播放键才真正出画面/出声。

进程管理用`fork+execlp("sh","-c","exec …")`而不是`popen`—`popen`拿不到pid，
关不掉`-re`睡眠中的ffmpeg；自建`Proc`类保留pid，可`SIGKILL`/`SIGSTOP`，
关停顺序固定为**先kill_tree再join**(反过来会UAF，点一下交互就能把OBS打死)。

---


## 页面转场与对象动画(v1.2.0新增)

希沃把这两样都放在`Slides/Slide_N.xml`里，不在Board.xml：

| 数据 | 位置 | 例子 |
|---|---|---|
| 页面转场 | 页根级`<TransitionKey>` | `Fade`/`SlideToLeft`/`Dissolve` |
| 对象动画 | 元素下`<Animations><Animation>` | `FadeIn`/`TranslateIn`/`ScaleIn`/`RotationIn`/`RotationFadeIn`/`RandomizedLinesInEffect` |
| 动画顺序 | 页根级`<AnimationOrders>` | 按动画Id排的播放序列 |

### 转场

进入某一页时用**该页自己的**`TransitionKey`，420 ms：

| TransitionKey | 效果 |
|---|---|
| `Fade` | 旧页盖在新页上渐隐 |
| `SlideToLeft/Right/Up/Down` | 旧页被推走，新页从另一侧推进来 |
| `Dissolve` | 16×9网格按固定随机序逐格消失，露出新页 |
| 其它/缺失 | 直接切(不演转场) |

### 对象动画

`.enbx`每页只有一张整页图，动画元素就是图里的一块像素。做法：

1. 把每个带动画的元素按`X/Y/Width/Height`从整页图里**裁出来**；
2. 底图上这几块用页面底色填掉(`<Background><ColorBrush>`)，得到"没有这些元素"的底图；
3. 按时间进度把裁出的块变换后贴回去。

支持的动画类型(都在真机验证过)：

| Type | 表现 |
|---|---|
| `FadeIn`/`FadeOut` | 透明度 |
| `TranslateIn` | 按`Orientation`/`Path`从起点滑到原位，带淡入 |
| `ScaleIn`/`GrowIn`/`ZoomIn` | 按`StartSize`→`EndSize`缩放，带淡入 |
| `RotationIn` | 按`Start`→`End`(0→360)绕元素中心旋转 |
| `RotationFadeIn` | 透明度(常与`RotationIn`成对，同时演角与透明度) |
| `RandomizedLinesInEffect` | 按行/列随机条带揭示 |

`Trigger` 决定什么时候演：

- **Click**：点一下演一个(放映时点画面右侧/`→`/滚轮下)
- **Before**：与上一个动画**同时**开始
- **After**：上一个动画**结束后**自动接上

页内动画没演完时，点击只推进动画、**不翻页**；全部放行且演完才翻页。
动画页在暂停状态下点击会自动恢复播放(否则点了没反应)。

> 实测：13页课件里第12页4个元素4个单击步、第13页8个元素5个单击步，
> 逐次点击能让元素按课件顺序一个个进场。

## 交互放映(右键源 → 交互(O)…)

- 左键右侧 → 下一页，左侧1/3 → 上一页，右键 → 上一页
- 滚轮上/下 → 上/下一页，双击/空格 → 暂停·继续
- `→/PageDown/N/Enter`下一页，`←/PageUp/P`上一页，`Home`首页，`End`末页
- 点在**页内音视频元件**上不翻页，而是显示它自己的控制条
- 曾经画在画布上的"像素层控制条"已彻底删除，**所有控制UI都是独立的GTK3窗口**，
  天然不进录制/推流画面

### 元素级媒体控制条

控制条是一个无边框、置顶、不接受焦点的GTK顶层窗口，贴在**该媒体元素自己**的显示矩形下方，
宽度=元素显示宽×1.6(下限420、上限880)，高34：

```
▶/⏸   进度条   0:05/1:45   音量条    🔊
```

- 默认隐藏，只有点到元件才露出；翻页立即收起
- 拖动进度条实时seek(260 ms节流)；音量条0–100实时生效(每块音频现读)
- 喇叭只认图标自身范围(`W-32..W-8`)，条右侧空白不响应，避免和后续按钮抢热区

> OBS 33的界面是Qt，进程里的GTK从未`gtk_init`，直接建窗会 `abort`
> (`Can't create a GtkStyleContext without a display connection`)。
> 所以插件自己起一条GTK线程跑独立`GMainLoop`，所有GTK调用经
> `g_main_context_invoke`投递；定时器必须用 `g_timeout_source_new`+`g_source_attach(ctx)`，
> 因为`g_timeout_add`只挂默认context，在GTK线程里根本跑不起来。

---

## Windows 版

`scripts/build-windows.sh` 可以在 Linux 上交叉编译出 Windows x64 的 `.so`→`.dll`，
用 llvm-mingw + 从 OBS 官方安装包里提取的 `obs.dll` 导出表造导入库，不需要 Windows 机器：

```sh
MINGW_BIN=~/llvm-mingw/bin \
OBS_DLL=/path/to/obs.dll \
OBS_INC=/path/to/libobs-headers \
ZLIB=/path/to/zlib \
sh scripts/build-windows.sh
```

产物只依赖 `obs.dll` 和系统 DLL（libgcc/libstdc++/winpthreads 都是静态链进去的），
扔进 `obs-plugins/64bit/` 就能用。

Windows 版的功能差异：

| 项 | Linux | Windows |
|---|---|---|
| 整页渲染 / 转场 / 对象动画 / 页内音视频 | ✅ | ✅ 完全一致 |
| GTK 媒体控制条（播放条/进度/音量） | ✅ | ❌ 未实现（OBS 那边是 Qt，没有 GTK） |
| 媒体暂停 | `SIGSTOP` 冻结 ffmpeg | 停止读管道，恢复后最多残留 ~0.2 s |
| 源列表图标 | `OBS_ICON_TYPE_SLIDESHOW` | 同左（OBS 不支持插件自带 PNG 图标） |

页内音视频在 Windows 上需要系统里有 `ffmpeg.exe` / `ffprobe.exe`
（放 OBS 安装目录或 PATH），因为解码是调子进程做的，不内嵌解码器。

## 普通 Linux 桌面版

`scripts/build-linux.sh` 出 x86_64 的 `.so` 安装包（tar.gz 里带 `install.sh`）。

和前两个平台的区别：**Linux 版不需要 libobs 开发包**。`.so` 里对 `obs_*` / `gs_*` /
`os_gettime_ns` / `blog` 的引用保持未定义，运行时由 OBS 进程自己的 `libobs.so` 解析——
`dlopen(RTLD_NOW)` 实测可过。所以只要 obs 头文件（`*.h`）+ zlib + simde 就能编。

```sh
chmod +x scripts/build-linux.sh
sh scripts/build-linux.sh /path/to/obs-headers /path/to/simde-parent
```

脚本会自动探测 GTK3 + freetype：

| 编译条件 | 结果 |
|---|---|
| 有 `libgtk-3-dev` + `libfreetype-dev` | 带播放控制条，功能与 Termux 版一致 |
| 没有 | 不出控制条，其余（转场/动画/自动播放/交互放映）不变 |

安装位置（`install.sh`）：

```sh
./install.sh               # ~/.config/obs-studio/plugins/obs-hht-source/
sudo ./install.sh --system # /usr/lib/x86_64-linux-gnu/obs-plugins/ + /usr/share/obs/obs-plugins/
```

用户目录那份同时写了两套结构：新式 `<Plugin>/obs-hht-source.so`（OBS 33+）和
旧式 `<Plugin>/bin/64bit/obs-hht-source.so`（OBS 27–32），装一次两个版本都能读到。

## 构建(Termux/Android实测)

```bash
g++ -shared -fPIC -std=c++17 -O2 -pthread -DHHT_HAVE_FREETYPE -DHHT_HAVE_GTK \
    $(pkg-config --cflags gtk+-3.0) \
    -I$PREFIX/include/obs -I$PREFIX/include/freetype2 -Isrc \
    -o build_hht.so \
    src/hht_core.cpp src/deck.cpp src/png_decode.cpp src/net_source.cpp \
    src/media_player.cpp src/obs_hht_source.cpp src/obs_net_source.cpp \
    -lobs -lz -lfreetype $(pkg-config --libs gtk+-3.0)
```

- `-DHHT_HAVE_FREETYPE`必须给，否则控制条文字不渲染
- `-DHHT_HAVE_GTK`不给也能编译，但控制条退化为空实现
- 没有libobs的机器可以用`tests/obs_stub`做语法检查：
  `g++ -std=c++17 -fsyntax-only -Itests/obs_stub -Isrc src/*.cpp`

安装：

```
~/.config/obs-studio/plugins/obs-hht-source/
├── bin/64bit/obs-hht-source.so
└── data/icon.png          # 物料图标(见「已知限制」)
```

---

## 已知限制

1. **OBS 33不支持插件自定义PNG图标**。`icon_type = OBS_ICON_TYPE_CUSTOM`会落到默认"文档"图标；
   `data/icon.png`、`data/obs-plugins/<mod>/icon.png`两条路径都实测无效(libobs二进制里没有该查找逻辑)。
   因此源图标只能用内置种类：课件源=`OBS_ICON_TYPE_SLIDESHOW`，投屏源=`OBS_ICON_TYPE_WINDOW_CAPTURE`。
   `data/icon.png`(希沃白板黑白样式)保留作项目物料，将来OBS支持即可直接启用。
2. GTK控制条依赖宿主OBS为Qt构建(OBS 29+都是)，且系统有GTK3运行时(Termux下`gtk+-3.0`3.24.52实测可用)。
3. `.hht`的运镜/笔迹回放依赖文档自带的timeline，缺timeline时退化为静态页。

---

## 冒烟测试

`~/smoke_run.sh <collection> <seconds>`起OBS → 自动录制 → 抽帧逐像素判定，不靠日志猜。已覆盖：

1. `.enbx`静态单页
2. `.deck`三页纯色轮换
3. 网络投屏(ffmpeg testsrc2 → `tcp://127.0.0.1:9999?listen=1`)
4. 希沃探针收包(UDP 7990/TCP 7991)
5. 混合大礼包13页动画模式
6. 页内视频静态播放(帧差证明在动)
7. 页内音频出声(`audio,48000,2`，mean −42 dB/max −5.4 dB)
8. 交互控制条：元素定位、播放暂停、拖动seek、音量、静音热区
9. **控制条不进录像**(抽帧对比：录像帧干净，交互窗口截图里可见)

---

## 既有的.hht细节

`.hht`支持两种呈现方式(属性面板切换)：

| 呈现方式 | 说明 |
|---|---|
| 静态整页(翻页) | 整页一次性渲染，适合当"讲义背景"用 |
| 逐笔回放(笔迹+运镜) | 底图缓存+笔迹层每帧重绘+镜头推拉，按时间轴播放 |

回放相关属性：**回放速度(%)**(10~400)、**循环播放**、**回放回到开头**。

---

## 许可

个人自用工程，未附带开源许可。`enbx`解析基于对公开格式的观察，未包含任何厂商代码。  
如果要用于课件讲授等场景，允许使用，但是严禁用于任何代码商业用途。
