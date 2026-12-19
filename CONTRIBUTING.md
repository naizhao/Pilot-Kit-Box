# 贡献指南 / Contributing

感谢你愿意参与 Pilot Kit Box。提交贡献前，请先读完成本节的两部分：
**贡献者许可协议（CLA）** 和 **开发约定**。

---

## 一、贡献者许可协议（CLA）

本项目采用“**你保留版权，同时授予维护者可再许可的权利**”模式，而不是
把版权转让给项目。这样做是为了让项目在保持 AGPL-3.0 开源的同时，仍能向
需要商业授权的用户签发许可。

### 1.1 你需要同意什么

当你以任何形式（Pull Request、补丁、Issue 中的代码片段、邮件、其他渠道）
向本项目提交贡献时，即表示你确认并同意：

1. **你保留贡献的版权。** 本协议不转让著作权。
2. **你授予维护者一项永久、全球范围、非独占、免版税、不可撤销的许可**，
   允许维护者（吴洪声 / Pilot Kit）及经其授权的实体：
   - 复制、修改、创作衍生作品；
   - 公开展示、公开表演、分发；
   - **再许可（sublicense）和重新授权（relicense）**，包括用于商业许可；
3. **你确认你有权授予上述许可。** 如果贡献是在雇佣关系或合同关系下完成的，
   你已获得雇主或委托方的授权；
4. **你理解你的贡献会以 `AGPL-3.0-only` 发布**，并可能被包含在采用其他
   许可条款的商业版本中；
5. **你提供的贡献是你原创的**，或你已注明其中第三方内容及其许可，且该许可
   与 `AGPL-3.0-only` 兼容。**不要提交 GPL-2.0-only、CC BY-NC 等不兼容
   许可下的代码。**

如果你不能接受以上条款，请不要提交代码，但仍非常欢迎你提交 Issue、
测试报告和设计建议——这些不构成 CLA 意义上的“贡献”。

### 1.2 为什么需要 CLA

如果没有 CLA，项目将无法：

- 在需要时调整开源协议；
- 向商业客户签发独立的商业许可；
- 在发现许可不兼容时调整授权方式。

这不是不信任贡献者，而是让项目在长期内保持授权上的可操作性。

### 1.3 提交方式

当前采用**声明式同意**：提交 PR 时，在 PR 描述中写明

> I have read and agree to the Contributor License Agreement in
> `CONTRIBUTING.md`.

维护者保留在引入外部贡献增多后改用 CLA Assistant 等自动化工具的权利。

---

## 二、开发约定

### 2.1 环境

- 固件：ESP-IDF 6.0.1，构建方式见 [`docs/BUILD.md`](docs/BUILD.md) /
  [`docs/BUILD-zh_CN.md`](docs/BUILD-zh_CN.md)
- 主机测试：`firmware/test/run_host_tests.py`
- 仿真器：`sim/`
- 硬件：KiCad 9/10，脚本需用 KiCad 自带的 Python 解释器（见
  `hardware/tools/` 各脚本头部）

### 2.2 提交前必须通过

- 固件构建成功，无新增警告；
- 相关 host 测试通过；
- 若改动涉及屏幕文案，必须更新 `firmware/scripts/i18n_catalog.py` 并重跑
  字体生成，否则中文会渲染成 `?`；
- 若改动涉及 i18n 枚举，必须强制全量重编（共用 build 目录会残留旧 `.o`，
  导致文案错位且不报错）；
- 硬件脚本改动后要实际运行验证。

### 2.3 代码风格

- 跟随所在文件既有风格，不引入新的格式化工具；
- 注释用中文，技术标识符保持原文；
- 不提交生成产物（`build/`、`managed_components/`、`datafiles/*.bin` 等
  已在 `.gitignore` 中忽略）。

### 2.4 不要提交的内容

- 任何真实密钥、令牌、私钥（只放在本地的 `.env` 里）；
- SD 卡数据文件（`datafiles/**/*.bin`、`*.pmtiles`）；
- 采购、打样等过程记录；
- 涉及核心 know-how 的过程性设计脚本，先与维护者确认归属。

### 2.5 硬件贡献

- 优先通过 Issue 讨论，避免直接改动 `hardware/` 下的发布包；
- 改动原理图/PCB 后需重新导出 Gerber 并更新 `release/`；
- 不接受把位号丝印移到 Fab 层来消除 DRC 违例的做法。

### 2.6 不支持的行为

- 提交由 AI 直接生成、未经构建与测试验证的大段代码；
- 为了通过测试而放宽阈值、跳过用例或删除断言；
- 引入新的第三方依赖而不更新 `THIRD_PARTY_NOTICES.md`。

---

## 三、许可

- 软件贡献按 `AGPL-3.0-only` 发布；
- 硬件与文档贡献按 `CC-BY-NC-SA-4.0` 发布；
- 完整分范围说明见 [`LICENSING.md`](LICENSING.md)。

---

## 四、联系方式

- Issue：<https://github.com/naizhao/Pilot-Kit-Box/issues>
- 商业授权：hongsheng@gmail.com

---

# Contributor License Agreement (English summary)

By submitting a contribution to this project, you confirm that:

1. You retain copyright in your contribution.
2. You grant the maintainer (WU Hongsheng / Pilot Kit) a perpetual,
   worldwide, non-exclusive, royalty-free, irrevocable license to
   reproduce, modify, prepare derivative works of, publicly display,
   publicly perform, distribute, **sublicense and relicense** your
   contribution, including under commercial terms.
3. You have the legal right to grant this license, including any required
   employer authorization.
4. Your contribution is provided under `AGPL-3.0-only` and may also be
   included in commercially licensed versions.
5. Your contribution is original, or any third-party content is clearly
   identified with a license compatible with `AGPL-3.0-only`. Do not submit
   code under GPL-2.0-only or other incompatible licenses.

State your agreement in the pull request description:

> I have read and agree to the Contributor License Agreement in
> `CONTRIBUTING.md`.
