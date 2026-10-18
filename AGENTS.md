# 项目工作约定

## 文档入口与事实来源

- 项目说明见 `README.md`；使用/隐私、开发/发布、源码结构分别见 `docs/usage-and-privacy.md`、`docs/development.md`、`docs/architecture.md`。
- 文档描述当前工作树，不自动代表已交付 APK；设计计划不是测试通过报告。修改功能、模型、权限、数据保存或构建流程时同步对应说明，记录未验证项。
- 版本以 `Versions.kt` 为准；实际 APK 版本、ABI、签名须检查产物。工作区旧文档的版本数字、Git 哈希命名和旧证书不能覆盖当前约定。

## 版本管理与默认授权

- 每批新的源码改动都必须自行更新 `build-logic/convention/src/main/kotlin/Versions.kt` 中的 `baseVersionName` 和 `baseVersionCode`。默认递增补丁号；一次任务修改多个源码文件时统一升版一次。
- 用户已默认授权每次版本号更新，无需再征求授权。若用户当次明确指定版本名，按指定值执行，但 `baseVersionCode` 仍须递增以支持覆盖升级。
- 仅文档修改或无源码变更的重复打包无需升版。默认 APK 版本名必须使用 `baseVersionName`，不得用 Git 提交号代替。
- 正式 APK 沿用最近交付正式版的既有签名，不新建或替换签名密钥。当前签名标识见 `../release-signing/arm64-release-20261007-093350/SIGNING-IDENTITY.txt`；不得打印或提交私钥、密码及签名凭据。
- 当前唯一开发源码目录是本目录。保留已有未提交修改，不在 `../history` 中修改源码；旧构建副本位于 `../history/release-build-历史构建副本`。
