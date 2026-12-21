# CHANGELOG

## 1.2.0（2026-12-21）

### 新增
- **页面转场**：按课件的 `TransitionKey` 演 Fade / SlideToLeft·Right·Up·Down / Dissolve（16×9 随机格溶解），420 ms
- **对象动画**：FadeIn/FadeOut、TranslateIn（Orientation/Path）、ScaleIn、RotationIn、RotationFadeIn、RandomizedLinesInEffect（按行/列条带揭示）
- 动画按 `AnimationOrders` 排程，`Trigger` 区分 单击 / 与上一个同时 / 上一个之后
- 点击推进动画：动画没演完不翻页；全部演完才翻页
- 动画页暂停时点击会自动恢复播放
- 新增 `src/enbx_anim.{hpp,cpp}`（解析转场与动画）、`DeckPage::patches/backdrop/patch_img`、`compose_page()`、`anim_reset/advance/busy/playing/states`

### 修复
- 纯动画页在静态模式下时间轴被"页时长 5 s"截断，动画演到一半就不动了
- 动画合成结果被过早缓存（`anim_settled` 在未放行时也可能为真）
- 单击被识别为双击会暂停，暂停后点动画毫无反应

### 已知限制
- 交互窗口与主预览在静态页时可能显示不同步（窗口开着的瞬间抓的是旧帧）

## 1.1.0（2026-12-21）

### 新增
- `.enbx` 页内音视频播放：视频按元素矩形叠在整页图上（RGBA 纹理），音频经 `obs_source_output_audio` 推送（f32le / 48 kHz / 双声道）
- 视频/音频解码走独立 ffmpeg 子进程（`fork + exec`，可控 `SIGSTOP` / `SIGKILL`）
- 交互放映新增**元素级媒体控制条**：GTK3 独立窗口，贴在媒体元素下方，含 播放/暂停、进度拖动、时间码、音量条、静音
- 控制条**默认隐藏**，点中页内音视频元件才显示，翻页立即收起
- 自动播放跟随课件：`ElementBehavior/IsAutoPlay=false` 的素材停在 0:00 等手动播放，进度条与按钮状态同步
- 页切换 320 ms 交叉淡化
- 源图标：课件源用 `OBS_ICON_TYPE_SLIDESHOW`，投屏源用 `OBS_ICON_TYPE_WINDOW_CAPTURE`
- 新增希沃白板黑白样式图标物料 `data/icon.png`

### 修复
- 静态页时间轴不推进，导致控制条进度条永远停在 0:00
- 静态页上播放键无效（`toggle_pause` 直接 return）
- 无边框 GTK 窗口设了 `resizable=FALSE` 后 `gtk_window_resize` 被忽略，窗口一直停在 200 px，点击落在条外并穿透到交互窗口翻页
- OBS 为 Qt 构建时进程内 GTK 从未初始化，直接建窗 abort；改为自建 GTK 线程 + 独立 `GMainLoop`
- `g_timeout_add` 挂的是默认 main context，在 GTK 线程里不触发；改用 `g_timeout_source_new` + `g_source_attach`
- 播放器 `close()` 先 `delete Proc` 再 `join` 读线程导致 UAF（点一下交互就把 OBS 打死）
- 事件线程与渲染线程同时 reset/fetch 播放器导致竞态，改为事件线程只写原子量
- `deck_page_start_ms` 返回 `int` 截断浮点，导致页边界前 51 ms 翻页卡住
- 页内音频元素没保存矩形，控制条按 0×0 定位
- 删除全部像素层控制条绘制代码（`fill_r` / `tri_r` / `draw_btn_icon` / `round_rect` / `fmt_ms` / `txt_spr` / `draw_txt` / `TxtSpr`）

### 已知限制
- OBS 33 不支持插件自定义 PNG 图标，`OBS_ICON_TYPE_CUSTOM` 会回退到默认图标

## 1.0.0
- 首个可用版本：`.hht` 逐笔回放、`.deck` 预转帧、`.enbx` 静态整页、网络投屏源、交互翻页

## 1.2.0-linux — 普通 Linux x86_64 安装包

- 新增 `scripts/build-linux.sh` + `installer-linux/`，产 `Seewo-Whiteboard-Player-1.2.0-linux-x86_64.tar.gz`
- 不依赖 libobs 开发包：libobs 符号保持未定义，运行时由 OBS 解析
- 自动探测 GTK3/freetype，有则编入播放控制条
- install.sh 同时铺新式（OBS 33+）与旧式（OBS 27–32）插件目录结构
