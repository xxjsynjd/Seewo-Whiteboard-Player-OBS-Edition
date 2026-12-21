Seewo Whiteboard Player · OBS Edition  v1.2.0
Linux x86_64 (glibc 2.35+ / Ubuntu 22.04 及以上)
====================================================

一、安装
--------
    tar xzf seewo-whiteboard-player-1.2.0-linux-x86_64.tar.gz
    cd seewo-whiteboard-player-1.2.0-linux-x86_64
    ./install.sh                 # 当前用户，装到 ~/.config/obs-studio/plugins/
    sudo ./install.sh --system   # 全机安装，装到 /usr/lib/x86_64-linux-gnu/obs-plugins/

重启 OBS，在「来源 +」里选「HHT 白板文档 (.enbx/.deck/.hht)」，双击选课件即可。

卸载：
    ./uninstall.sh            # 或 sudo ./uninstall.sh --system


二、功能
--------
· 直接读 .enbx / .deck / .hht 课件，不依赖希沃客户端
· 整页 PNG 直渲染（不二次排版），页面转场 5 种（淡入/四向推入/溶解）
· 页内对象动画：淡入淡出、位移、缩放、旋转、旋转淡入、随机线条，
  按 AnimationOrders 顺序、Trigger(Click/Before/After) 放行，点击推进
· 页内音频/视频自动播放，跟随 IsAutoPlay
· 附带 net_mirror_source（ffmpeg 拉流）与 seewolink_mirror_source（投屏接收端）


三、这一版与 Termux 版的差别（重要）
--------
本包是 x86_64 桌面 Linux 版，编译时**未启用 GTK 控制条**（HHT_HAVE_GTK），
所以不显示「选中音视频元件后在下方浮出的播放/进度/音量工具条」。
其余功能（转场、对象动画、自动播放、交互放映）与 Termux 版一致。

需要控制条，用源码自己编，装好 GTK3 开发包即可：

    sudo apt install libgtk-3-dev libfreetype-dev
    g++ -shared -fPIC -std=c++17 -O2 -pthread \
        -DHHT_HAVE_GTK -DHHT_HAVE_FREETYPE \
        $(pkg-config --cflags gtk+-3.0 freetype2) \
        -I<obs头目录> -Isrc -o obs-hht-source.so \
        src/hht_core.cpp src/deck.cpp src/enbx_anim.cpp src/png_decode.cpp \
        src/net_source.cpp src/media_player.cpp src/obs_hht_source.cpp src/obs_net_source.cpp \
        $(pkg-config --libs gtk+-3.0 freetype2) -lz
    ./install.sh   （把编好的 .so 覆盖进包目录的 obs-hht-source/ 再执行）

（另注：Linux 编译 libobs 相关头需要 simde，apt install libsimde-dev 或从
 github.com/simd-everywhere/simde 取头文件加到 -I。）


四、依赖
--------
运行时只依赖系统自带的 libz / libstdc++ / libc，libobs 的符号由 OBS 进程提供。
ffmpeg 仅在用 net_mirror_source 拉流时需要，可选：

    sudo apt install ffmpeg


五、排查
--------
· 来源列表没有插件 → 看 ~/.config/obs-studio/logs/ 最新日志里搜 obs-hht-source
· 提示 "Failed to load module" → 多半是 glibc 版本低于 2.35（本包在 Ubuntu 22.04 编译）
· 课件打不开 → 确认扩展名是 .enbx / .deck / .hht，并且是希沃白板 5 导出的

MIT License · Copyright (c) 2026 沈诗淳 (xxjsynjd)
https://github.com/xxjsynjd/Seewo-Whiteboard-Player-OBS-Edition
