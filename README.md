# 轩辕剑叁外传·天之痕 · 鸿蒙 / 安卓 移植版

> **本仓库不含任何游戏资源**（剧情数据、地图、音乐、影片、字体等均不提供）。  
> 要运行必须自备**正版《轩辕剑叁外传·天之痕》**的游戏数据，放到应用提示的目录里。  
> 本项目仅供**个人学习、研究与技术交流**，不得用于任何商业用途，不得分发游戏资源。

---

## 这是什么

把 PC 版《轩辕剑叁外传·天之痕》的数据，跑在 **HarmonyOS** 与 **Android** 上的移植外壳：

- **引擎**：基于开源重写项目 [OpenSWD3e](https://github.com/Ouroboros/OpenSWD3e)（source-available，无 LICENSE）交叉编译，分别产出 `libmain.so`（鸿蒙，SDL3 的 `libmain.so` 约定）与 `lib/arm64-v8a/libmain.so`（安卓）
- **外壳**：鸿蒙为 ArkTS（XComponent + 虚拟手柄 + 修改器）；安卓为 Java（SDLActivity + 内置键盘 + 虚拟手柄 + 修改器）
- **资源**：运行时读取用户自备的 PC 版数据；字库与启动器资源由脚本从用户自己的 `swd3e.exe` 生成（仓库不附带）

## 截图

> 全部裁到只剩游戏画面，不含桌面 / 系统栏 / 任何个人信息。

**鸿蒙（平板 / PC，窗口化）**

![对话](shots/pc-dialogue.jpg)
![战斗](shots/pc-battle.jpg)

**鸿蒙手机（全屏 + 虚拟手柄）**

![月河村](shots/phone-harmonyos.jpg)

## 下载

| 平台 | 文件 | 说明 |
|---|---|---|
| **Android** | `bin/xyj-tianzhihen-1.0.2-android-arm64.apk` | debug 签名，**可直接安装**；arm64-v8a，Android 8.0+ |
| **HarmonyOS** | `bin/xyj-tianzhihen-1.0.2-harmonyos-unsigned.hap` | **未签名**，需自行用 DevEco Studio 或 `hap-sign-tool` 签名后安装 |

校验值见 [`bin/SHA256SUMS`](bin/SHA256SUMS)。

### Android 安装

```bash
adb install -r xyj-tianzhihen-1.0.2-android-arm64.apk
# 或把 APK 拷到手机，用文件管理器点开安装（需允许未知来源）
```

首次启动会提示缺少资源，按应用内提示导入**你自己的**正版数据（`swd3e.dat / *.tsw / Music/ / video/` 那一套，目录布局：`<应用私有目录>/game/MAINDIR/swd3e/`，`video/` 为其兄弟目录）。

### HarmonyOS 安装（未签名，需自己签）

```bash
# 用自己的证书 + profile 签名（profile 需绑定设备 UDID）
java -jar hap-sign-tool.jar sign-app \
  -keyAlias <别名> -signAlg SHA256withECDSA \
  -mode localSign -appCertFile <证书.cer> -profileFile <profile.p7b> \
  -inFile xyj-tianzhihen-1.0.2-harmonyos-unsigned.hap \
  -keystoreFile <密钥库.p12> -outFile signed.hap \
  -keyPwd <密码> -keystorePwd <密码>

hdc install -r signed.hap
```

## 操作

- **触屏**：左下方向盘、右下 選單/取消/確認；右上/左下「改」开修改器
- **键盘鼠标**（平板/PC）：方向键走路、Enter 开菜单、Esc 关菜单、鼠标点击交互
- **修改器**：金钱 / 满血 / 等级 / 属性 / 经验 / 跳剧情事件 / 剧情旗标

## 已知限制

- 战斗转场偶发一帧花屏（自动恢复）
- 高分辨率重绘默认关闭（开启后帧率偏低）
- 过场影片在部分数据版本里需自行确认 `video/` 目录布局
- 鸿蒙包为**未签名**，签名材料与设备绑定需自行处理

## 免责声明

1. **本仓库不包含、也不分发任何游戏资源**（剧情、地图、图像、音乐、影片、字体等），亦不提供下载方式。
2. 《轩辕剑叁外传·天之痕》的著作权归**大宇资讯（Softstar）**所有。使用本项目必须自备合法取得的正版游戏数据。
3. 引擎 OpenSWD3e 为 source-available 项目且**未附带 LICENSE**，其使用受原作者条款约束；本项目仅作个人学习研究之用。
4. 本项目**不得用于商业用途**，不得二次分发游戏资源，不得上架任何应用商店。
5. 使用本项目产生的任何后果（包括但不限于数据丢失、设备异常、法律风险）由使用者自行承担。
6. 如有侵权，请联系删除；本项目将在收到通知后立即停止分发相关内容。

## 构建

构建脚本与适配说明在 `docs/`（鸿蒙侧 `devecocli build`；安卓侧 `android/build.sh`，可在无 Android SDK 的 aarch64 主机上出包）。

## 致谢

- [OpenSWD3e](https://github.com/Ouroboros/OpenSWD3e) —— 逐函数对照原版汇编的重写引擎
- [SDL3](https://github.com/libsdl-org/SDL) —— 跨平台层（含鸿蒙/安卓后端）
- 大宇资讯 —— 原版游戏
