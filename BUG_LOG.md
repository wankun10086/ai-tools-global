# Reedbench 问题与回归记录

每次发现或复发都追加条目，保留原记录。用日期、编号和受影响的版本定位，记录现象、影响、复现、根因、处理、验证方法和状态。自动生成的 OPEN 条目需要补充排查结论。仅使用脱敏数据。

### 2026-12-12 | WEB-001 | 已修复 | 清空搜索后分类仍生效

- 复现与影响：使用六款工具的测试目录，选择 MCP 分类并搜索无结果的词，点击清空。旧版仍保留分类和地址栏参数，工具列表不完整。
- 根因与修复：默认表单重置与筛选更新的时序冲突。`ecc4441` 改为显式清空查询、分类并同步网址，最后恢复输入焦点。
- 回归：清空后恢复六项，选 MCP 后只剩一项，再清空后恢复六项。原始验收见 [设计复核](design-qa.md)。

### 2026-12-12 | BUILD-001 | 已修复 | 首次读取构建历史失败

- 复现与影响：构建记录脚本初版在没有 `BUILD_LOG.md` 的历史上执行 `-Status`，Git 报 unknown revision，无法从 0 开始计数。首次在官网仓库复现，同一脚本的修复已同步。
- 根因与修复：PowerShell 解析函数参数时消耗了裸 `--`。调用 Git 包装函数时将路径分隔符写成字符串 `'--'`。
- 回归：在尚无构建日志的分支执行 `pwsh -File scripts/Build.ps1 -Status`，已验证显示 0/2。

### 2026-12-12 | BUILD-002 | 已修复 | Windows 测试仓库换行符导致校验失败

- 复现与影响：第一版隔离测试关闭了 Git 换行转换，Windows 生成的 CRLF 文件触发 `git diff --cached --check`，测试仓库首次提交中断。未影响产品构建。
- 处理与回归：只在临时测试仓库设置 `core.autocrlf=input`。运行 `pwsh -File scripts/Test-Build.ps1` 检查首次启动、分支隔离、失败保留、断网补推和下一组计数。

### 2026-12-13 | DEPLOY-001 | 已修复 | 首次部署的临时检查误报不可用

- 版本与影响：`a0d64fe`。临时检查在容器刚启动时收到连接重置，随后从 VPS 通过公网检查时收到 403。Chrome 和 curl 可以访问，未发现页面缺失。
- 复现与根因：在容器开始监听前立即请求，单次检查可能失败。另用 Python urllib 的默认客户端标识从 VPS 访问正式站时，Cloudflare 按客户端特征拒绝请求，见 [错误 1010 说明](https://developers.cloudflare.com/support/troubleshooting/http-status-codes/cloudflare-1xxx-errors/error-1010/)。
- 处理与回归：在部署后检查中使用明确的 Reedbench 检查程序标识，对连接异常和临时服务错误做有限重试。保留 Cloudflare 防护，遇到 403 直接报告。容器就绪后本地回环检查通过，VPS 公网复查返回 200，`node scripts/check-vps.mjs` 已验证正式站文件、跳转与视频分段请求。

### 2026-12-13 | DEPLOY-002 | 已修复 | 不同网络的正式站 HTML 不一致

- 版本与影响：`a0d64fe`。从本地和 VPS 分别经公网读取同一正式站，VPS 一侧的 18 页 HTML 多出站点未包含的性能统计脚本，其余 34 个文件一致。
- 复现与根因：对比公开 HTTPS 响应和同版源文件。部分响应包含 Cloudflare Web Analytics 自动插入的 beacon。见 [Cloudflare 自动注入说明](https://developers.cloudflare.com/web-analytics/faq/)。
- 处理与回归：仅为本站 HTML 增加 `no-transform`，不改变整个域的配置。热加载后从本地和 VPS 两个网络复查，52 个文件均与构建逐字节一致，18 页 HTML 均返回预期响应头。后续运行 `node scripts/check-vps.mjs` 复查。

### 2026-12-13 | BUILD-003 | 已修复 | 推送成功但远端核验失败时丢失待处理状态

- 版本与影响：`1601832`。推送更新了本地跟踪分支后，若远端哈希核验失败，旧版仅依据跟踪分支计数，会显示 0/2，容易漏掉核验与后续发布。
- 复现：在临时镜像用 `uploadpack.hideRefs` 隐藏 main，完成第二次构建并推送，检查跟踪引用和远端核验结果。
- 修复与回归：推送前按分支持久化待核验提交，核验通过后才切换至待部署状态。`pwsh -File scripts/Test-Build.ps1` 已覆盖核验失败保持 2/2、补推后只部署一次及独立重试部署。
