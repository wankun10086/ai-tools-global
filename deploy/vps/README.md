# Reedbench 官网自动发布

[正式站](https://reedbench.20264096.xyz/) 默认英文，法语、德语、简体中文、繁体中文分别位于 `/fr/`、`/de/`、`/zh/` 和 `/zh-hant/`。Cloudflare 代理该子域名。Docker Compose 项目在 VPS 的 `/home/Reedbench`，Caddy 只读挂载 `site` 并提供 `site/current` 下的静态文件。

## 账号服务

官网登录窗口位于各页的 `#account`。Caddy 将同源的 `/api/auth/*` 转发到 Compose 内部的 `auth:8080`。外部只使用原有的 HTTPS 入口。账号服务以独立用户运行，不挂载静态发布目录。SQLite 数据库和会话保存在 `/home/Reedbench/accounts/`，与 `site/releases/` 分开。网站版本切换、回滚与清理均不改变账号数据。

现有服务器已配置。新服务器由运维管理员在 `/home/Reedbench` 完成以下步骤。

1. 将仓库 `server/` 里的全部 `.mjs` 文件放进 `auth/`，由 root 持有并允许容器只读。使用本目录的 `compose.yaml` 与 `conf/Caddyfile`，为 UID/GID 10002 创建权限为 0700 的 `accounts/`。按下文安装 `library/`。私有数据库、资料、日志及备份均不得放进静态站点目录、Git 或发布包。
2. 执行 `docker compose config -q`、`docker compose up -d auth`。首次初始化在服务器交互终端执行 `docker compose exec auth node /app/admin.mjs admin`，按提示设置独立密码。只允许初始化一次，管理员不通过网页创建。已有数据库不要重复初始化。
3. 校验并加载 Caddy 配置。用 `docker compose ps` 检查健康状态。通过公网访问 `/api/auth/session/` 时，无登录凭证的请求应返回 HTTP 200、`{"user":null}` 和 `Cache-Control` 中的 `no-store`。自助注册只创建普通用户，管理员仍可代建账号，临时密码通过私密渠道交付。
4. 只更新前端时仍按下方的自动发布流程。更新服务端程序需单独审核，先备份账号数据库，在新旧页面都能使用的前提下更新 `auth/` 并重启该容器，然后验证会话接口。维护数据库时使用 SQLite 一致性备份，或停服后备份整个 `accounts/`。不要只复制运行中的主数据库文件。

正式站发布账号没有修改服务端代码、资料或账号数据库的权限。`node --test tests/auth.test.mjs tests/library.test.mjs` 使用临时数据库与合成资料测试注册、收款配置、审批、撤销、会话及受限内容，无须生产凭据。

## 项目资料与收款

- 每个付费项目在 `/home/Reedbench/library/<项目标识>/` 维护一份 `content.json` 和引用的 WebP。项目标识取自 `src/content/tools/` 的文件名，不含扩展名。目录属主和组为 `root:10002`，目录使用 `0750`，文件使用 `0640`。只有账号服务以只读方式挂载 `/library`。本地联调对应 `~/.reedbench-dev/library/`，静态构建不依赖此目录。
- 清单按 `en`、`fr`、`de`、`zh` 和 `zh-hant` 分组，每种语言填写 `headline`、`description`、`steps`、`notes`、`guide`（标题和四段练习）、`studies`。每张样稿填写 `id`、`label`、`alt`、`lesson` 和同目录的 `file`。格式和大小校验见 `server/library.mjs`。单独备份并校验资料，服务启动时会读取快照。更新资料后运行 `docker compose restart auth`。
- `/api/auth/catalog/` 仅列出成功加载的项目标识。正文与图片接口匿名访问返回 401，未授权的普通用户返回 403。正式发布会核对目录和静态付费项目一致。回滚到旧的公开版本可能重新公开旧样稿，切换前核对目标版本的权限规则。
- 申请、审核状态、收款设置与用户数据存储在同一 SQLite 数据库中。管理员在「我的账号」设置价格和收款说明，按项目逐人核款授权。可留空或添加 Stripe、PayPal 托管链接。无需支付密钥，服务器不会通过付款参考号或跳转结果自动开通。具体步骤见[官网维护说明](../../README.md#申请收款和授权)。

## 日常发布

在已配置发布密钥的维护电脑上使用 PowerShell 7、Git、OpenSSH、tar、npm 和仓库指定的 Node 版本。按 [项目规则](../../AGENTS.md) 查看问题日志并复核暂存区。

```powershell
pwsh -File scripts/Build.ps1 -Status
pwsh -File scripts/Build.ps1 -Message "说明本次实际改动或验证目的"
```

每个分支第 1 次成功构建只在本地提交。第 2 次推送到 GitHub 并核对哈希。仅官网 `main` 继续发布，成功补推也会触发。普通 `git push`、`npm run build`、工具仓库和 GitHub Pages 预览不会触发正式发布。

1. `scripts/deploy-vps.mjs` 从已核验的完整提交导出源码，在临时目录执行 `npm ci` 和正式站构建。固定 `SITE_URL=https://reedbench.20264096.xyz/` 及 `INDEX_SITE=true`，不受本地预览环境影响，也不覆盖工作目录的 `dist`。发布打包不增加构建次数。
2. 客户端仅上传公开静态文件，排除 Pages 的 `_headers`。服务器接收器持有排他锁，验证包的 SHA-256、文件路径、五种语言的页面集合与首页规范链接、站点地图和 GitHub 公开仓库的 main 哈希。未压缩 tar 上限 128 MiB，最多 4096 个条目。新增路由或资源类型时一并检查 `receive.py` 的允许列表和测试。
3. 通过后写入 `site/releases/<完整提交哈希>`，原子切换相对链接 `site/current`。客户端通过公网运行 `scripts/check-vps.mjs`，核对 HTTP 跳转、HTTPS、Cloudflare 响应、匿名会话接口、付费项目目录、正文和图片拒绝匿名访问、五语注册登录与切换入口、全部发布文件的内容及视频分段请求，再核验 GitHub 哈希。接收器收到对应提交的确认后才记录成功，并清理过期版本。
4. 接收器收到失败、断线或在 180 秒内没有收到确认，会恢复原链接。若进程被强制终止或主机掉电，下次接收时根据 `site/.deploy-state.json` 中的 `pending` 恢复未确认的切换。兼容旧版 `site/.pending`。不要手工移除事务记录。

## 保留与清理

- `confirmed` 按成功确认的先后顺序保存最近三个不同版本，包括当前版本和两个可回滚版本。同一提交重试不重复占位。未通过验收的新目录在回滚后清理，不挤掉成功版本。
- 确认记录与过期队列 `cleanup` 在同一次原子替换中保存。删除前检查目录身份、当前链接、保留列表、挂载点、符号链接和文件路径。未登记的目录不参与淘汰，不按修改时间或提交号猜测顺序。
- 删除失败会告警并留待下次接收时重试。已确认的版本继续提供服务。若告警持续，检查 `cleanup` 中对应目录的权限和意外文件。不要清空状态文件或批量删除 `site/releases`。
- 从旧接收器升级时，管理员持有 `site/.publish.lock` 排他锁，确认没有待处理切换，核实当前链接和历史成功记录。首次迁移将原有最多三个成功版本从旧到新写入 `{"confirmed":["releases/旧提交号","releases/当前提交号"]}`，使用实际的十六进制提交号。状态文件由发布用户持有，权限为 `0600`。发布用户需能清理已登记版本的目录。接收器首次写入时会补充目录设备号和 inode。已经初始化的服务器无需重复迁移。

## 查看状态和重试

| 状态 | 操作 |
| --- | --- |
| 推送或远端核验失败 | `pwsh -File scripts/Build.ps1 -RetryPush`，核对通过后按分支继续。 |
| GitHub 已同步，VPS 发布或验收失败 | 排查 SSH、网络和 CDN 缓存后执行 `pwsh -File scripts/Build.ps1 -RetryDeploy`，从原提交重新生成正式包，不追加维护提交。 |
| HEAD 或远端已变化 | 不重放旧版本。新的 main 构建对核验通过后会替代待部署版本。 |

待处理状态保存在当前仓库的 Git 目录中，使用 `-Status` 查询。断线时若确认已到达服务器但客户端没有收到回复，重试会校验既有同名版本。若站点需要手动回滚，由管理员持有 `site/.publish.lock` 排他锁，确认没有待确认切换，核实目标目录属于保留列表后在 `/home/Reedbench` 执行 `ln -s releases/旧版本号 site/.rollback` 和 `mv -Tf site/.rollback site/current`，再复查对应版本的各语言页面。手动切换不会改变自动发布的成功顺序。

## 发布账号和服务器维护

当前服务器已初始化。每台新的发布电脑在用户的 `~/.ssh/` 下独立生成专用 Ed25519 密钥，并经可信渠道核对服务器主机指纹，预存到 `known_hosts`。以下是独立配置文件 `~/.ssh/reedbench-vps.conf` 的格式。将占位的主机名替换为 VPS 地址。

```sshconfig
Host reedbench-vps
    HostName vps.example.invalid
    Port 22
    User reedbench-publish
    IdentityFile ~/.ssh/reedbench-publish
    IdentitiesOnly yes
    IdentityAgent none
    HostKeyAlgorithms ssh-ed25519
    StrictHostKeyChecking yes
    BatchMode yes
```

- 管理员维护受限系统用户 `reedbench-publish`，主目录为 `/home/Reedbench/deploy`，账户密码锁定，不加入 Docker 或 sudo 组。仅 `site` 和 `site/releases` 需要给发布用户写权限，Caddy 需要读权限。已有站点必须具有可用的 `site/current` 相对链接。
- 接收程序、主目录和 SSH 授权文件由 root 持有。管理员审核后将 `receive.py` 放入上述主目录。每个发布公钥占 `deploy/.ssh/authorized_keys` 一行，前缀为 `restrict,command="/usr/bin/python3 -I -B /home/Reedbench/deploy/receive.py"`，空格后接完整公钥。私钥只留在发布电脑。撤销权限时移除对应公钥。
- 服务器需有 Python 3.11 或以上、Git 和访问公开仓库的 HTTPS 网络。Compose 文件、Caddy 配置、接收器及证书不由自动发布账号修改。管理员更新这些文件时单独校验。保留端口 80 的 ACME 验证路径，用于签发和续期证书。证书和运行状态保存在 `data` 和 `config`，禁止上传至 Git。
- 离线回归执行 `pwsh -File scripts/Test-Build.ps1`、`node --test tests/deploy.test.mjs` 及 `python -B deploy/vps/test_receive.py`。Linux 会额外验证真实的文件锁和符号链接。单独运行 `node scripts/check-vps.mjs` 时，本地需有与线上提交匹配的正式版 `dist`。
