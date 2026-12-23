# OrbNet 开发源码快照

仓库与源码包使用同一份源码和构建命令。导出当前提交使用 `git archive --format=zip -o OrbNet-source.zip HEAD`，发布前复核授权和文件清单。

基于 3d7269716d0d025ff9966450c3d96d157b2af4e5，保留 Windows 2.1.1 Test2 与路线图。原仓库无 Git 子模块。根 [LICENSE](LICENSE) 为 [GNU Savannah 的 coreutils COPYING](https://git.savannah.gnu.org/cgit/coreutils.git/plain/COPYING)，SHA-256 为 `3972dc9744f6499f0f9b2dbf76696f2ae7ad8af9b23dde66d6af86c9dfb36986`。OrbNet 自有代码仅采用 GPL-3.0-only，分别授权的文件和第三方组件保留原声明。

本快照排除历史、个人路径、私有配置、调试密钥、缓存、设计稿、原图标、来源未核实的旧 Spider、修改状态不明的内核、Wintun DLL 及 GeoLite2。替代实现包括按本项目调用约定重写的 Spider 和原创三节点图标（SVG、Android Vector、PNG、ICO、ICNS 均采用 GPL-3.0-only）。默认构建已包含全部图标。桌面图标可按 README 重新生成，Android 矢量独立维护。

见[三端构建](BUILD.md)和[第三方声明](THIRD_PARTY_NOTICES.md)。Windows 改用官方 Mihomo，桌面国家库改用可署名再分发的数据，定位与旧版本可能不同。未内置 TVBox 插件或用户订阅。此开发源码包不保证重现任何历史安装包，也不代表三端完成运行时验收。
