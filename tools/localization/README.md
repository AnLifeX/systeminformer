# 简体中文注入工具

本目录是 `zh-CN` 分支的确定性汉化层。上游 C、C++ 和资源文件不会长期保存生成后的中文改动；
CI 会在编译前应用汉化目录，编译结束后 runner 随即销毁。

当前目录覆盖主窗口、常用菜单和对话框、进程/服务/网络列，以及部分内置插件。
由于 System Informer 的可见文本分散在大量源文件中，汉化会根据实际测试逐步扩展。

## 文件说明

- `zh-CN.json`：汉化规则目录；
- `localize.py`：检查、注入和还原工具；
- `tests/`：脚本单元测试；
- `New-UpdateMetadata.ps1`：生成并签署内置更新器元数据，同时写入上一 Release 到本次 Release 之间的全部 Git 提交；
- `RELEASE.md`：安装包、GitHub Release 与签名配置说明；
- `.gitignore`：忽略本地 Python 缓存等生成内容。

## 常用命令

在仓库根目录运行：

```powershell
# 确认所有规则仍能精确匹配上游原文
python tools/localization/localize.py check --state source

# 将简体中文文本注入工作区
python tools/localization/localize.py apply

# 确认所有规则均处于已汉化状态
python tools/localization/localize.py check --state translated

# 静态审计高置信度 UI 文本，列出尚未纳入目录的菜单、列名、弹窗等
python tools/localization/localize.py audit

# 只审计指定目录或文件（--path 可以重复）
python tools/localization/localize.py audit --path SystemInformer --path plugins/WindowExplorer

# 合并上游后、提交前：按上游改动调整译文表（--base 为合并前的提交）
python tools/localization/localize.py reconcile --base HEAD

# 将生成的源码改动还原为上游原文
python tools/localization/localize.py revert

# 运行脚本测试
python -m unittest discover -s tools/localization/tests -v
```

`apply` 和 `revert` 都具有幂等性：重复执行不会重复修改。脚本会保留原文件是否含 UTF-8 BOM
以及原有换行符格式。

`audit` 不修改源码。它扫描主程序、插件和 `phlib` 中高置信度的用户界面文本入口，包括资源
对话框、菜单、列表列名、窗口文字以及状态/错误/确认弹窗，并按文件与行号报告尚未纳入目录的
候选文本。它用于发现很难靠人工触发的异常分支，但结果仍需人工排除协议值、路径和调试文本；
静态审计不是完整的运行时覆盖率证明。

完成本地查看后务必执行 `revert`，不要把注入后生成的 C/RC 文件提交到 `zh-CN` 分支。

## 目录格式

`zh-CN.json` 中的普通规则包含：

- `id`：稳定且唯一的规则编号；
- `path`：相对于仓库根目录的文件路径；
- `context`：只包含一个 `{text}` 标记的精确上下文；
- `source`：上游原文；
- `translation`：简体中文译文；
- `expected`：可选，预期匹配次数，默认是 `1`；
- `keep`：可选，不替换的用法列表，由 `reconcile` 写入。例如 `PhEqualString2#1` 表示传给
  `PhEqualString2` 第 2 个参数的同名字符串保持英文。确认可以翻译后，删掉该项并更新 `expected`。

示例：

```json
{
  "id": "main-tab.processes",
  "path": "SystemInformer/mainwnd.c",
  "context": "PhMwpCreateInternalPage(L\"{text}\", 0, PhMwpProcessesPageCallback);",
  "source": "Processes",
  "translation": "进程"
}
```

同一文件中使用相同字符串格式的多条规则可以放进 `groups`。组统一提供 `id`、`path` 和
`context`，每个 `items` 项只需要自己的 `id` 后缀、`source`、`translation` 和可选的
`expected`。加载后仍会展开为同样严格的精确匹配规则。

## 安全校验

脚本遇到以下情况会直接失败：

- 上游原文或上下文发生变化；
- 实际匹配次数与 `expected` 不同；
- printf 占位符发生增删；
- 大括号占位符、转义序列或 Win32 快捷键标记发生破坏；
- 两条规则生成相同的源文本片段或目标文本片段；
- 路径试图离开仓库，或目标不是 UTF-8 文本文件。

这样设计是为了让上游变化显式暴露，避免“尽力替换”误伤无关的程序逻辑。

## 随上游调整译文表

`reconcile` 比较合并前后的源码，根据字符串传给哪个函数、赋给哪个变量来判断用途：

- 出现次数变多：与已翻译处用法相同，或传给已知界面函数的，照常替换；用于比较、查找等程序判断，
  或无法确定的，写入 `keep` 保持英文；
- 出现次数变少：更新 `expected`；
- 完全消失：移除规则。一次超过 50 条时直接失败，不修改译文表。

调整后的译文表仍需通过上面的全部严格校验。

## 添加汉化规则

1. 确认可见文本确实面向用户，不是内部协议值；
2. 使用尽量小、但足以唯一定位的 `context`；
3. 使用统一、准确的 Windows 专业术语；
4. 执行源状态检查、注入、已翻译状态检查和测试；
5. 实际打开 CI 产物检查截断、乱码、菜单快捷键和语义；
6. 完成后执行 `revert`，只提交目录与工具修改。

不要翻译 API 名称、命令行开关、文件路径、注册表名称、协议字段、持久化设置键或其他机器可读字符串。

## CI 构建与发布条件

完整 Windows Release 构建只在以下情况运行：

- 手动运行 `zh-CN build`；
- 推送的提交信息带 `[release]`，包括 `zh-CN upstream sync` 自动合并上游时的提交。

普通提交可能显示为 `skipped`，但不会占用 Windows runner 或上传 Artifact。提交信息包含 `[build]` 时只构建
x64 主程序及其必需的 x86/WOW64 辅助组件，并将 `Release64` 的内容直接作为单个 Artifact 上传；不会生成
ARM64 或独立 i386 成品。Artifact 保留期为 1 天。

`zh-CN upstream sync` 每天镜像官方 `master`，并把最新一个能编译的提交合并进 `zh-CN`，详见仓库 README 的“上游同步”。
手动发布汉化改动时不需要手工创建 Tag，直接在 Actions 中运行 `zh-CN build` 即可。
