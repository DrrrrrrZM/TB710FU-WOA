# AI-Generated Content Disclosure / AI 生成内容声明

**Status: explicitly marked AI-generated contribution.**

The files added under `drivers/tb710pogo/` in this contribution — including
driver C sources and headers, host tests, `build.sh`, install/package helper
scripts, and documentation — were drafted and iteratively modified primarily
by an **AI coding assistant: DeepSeek Harness, model `deepseek-v4.1-flash`**.
The assistant operated under the direction of the human contributor who owns
this branch. This notice also applies to the accompanying PR description and
commit message unless a specific part says otherwise.

本分支 `drivers/tb710pogo/` 下新增的驱动 C 源码/头文件、主机测试、构建脚本、
安装/打包辅助脚本和文档，主要由 **AI 编程助手 DeepSeek Harness
（模型 `deepseek-v4.1-flash`）** 在人类贡献者指导下生成并迭代修改；随附的 PR
描述与提交说明也适用本声明。这是**明确标识的 AI 生成内容**。

## Human contribution

The human contributor supplied the task requirements, repository conventions,
hardware access, on-device observations and logs, and decisions about which
variants to test or roll back. The human remains responsible for reviewing the
work and deciding whether it is suitable to publish or merge. Human
participation does not mean the AI output has been audited line-by-line.

人类贡献者提供了任务需求、仓库约定、实机访问、设备观测和日志，以及测试/回退
方向的决定。人类参与不代表 AI 输出已经过逐行审计；最终审查和合并决定必须由
人类维护者完成。

## Scope and limitations

- AI assistance covers design drafts, code generation/editing, host-side test
  and model updates, documentation and static-analysis-driven debugging.
- Earlier project history, hardware facts and some protocol understanding come
  from the existing repository and prior human/upstream work. Device logs came
  from real TB710FU hardware, not from the AI.
- AI-generated code can contain factual errors, security defects, licensing
  mistakes or unsafe kernel operations. **Nothing in this directory is
  independently reviewed, production-ready or endorsed by the repository
  maintainers, Lenovo, Qualcomm, Microsoft or any vendor.**
- This is an experimental, diagnostic-enabled build. It writes verbose logs
  to `C:\Windows\tb710pogo.log` / `tb710pogo_diag.log`; review memory use,
  privacy and test-signing/install risks before executing it on hardware.
- The latest revision's real-device latency or gesture behavior has not been
  fully validated. See `README.md` for known latency, lifecycle and unfinished
  work items; do not interpret host test passes as hardware validation.

## Licensing / review request

The contribution is offered for independent human review under the repository's
existing MIT license for TB710FU-specific original sources. Maintainers are
requested to treat it as an explicitly AI-generated contribution, verify the
code and tests themselves, and request changes or close the PR if it does not
meet project quality, safety or licensing standards.
