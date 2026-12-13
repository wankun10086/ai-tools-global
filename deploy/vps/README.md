# Reedbench 官网自动发布

正式站为 [英文首页](https://reedbench.20264096.xyz/) 和 [中文首页](https://reedbench.20264096.xyz/zh/)。Cloudflare 代理该子域名。Docker Compose 项目在 VPS 的 `/home/Reedbench`，Caddy 只读挂载 `site` 并提供 `site/current` 下的静态文件。

## 日常发布

在已配置发布密钥的维护电脑上使用 PowerShell 7、Git、OpenSSH、tar、npm 和仓库指定的 Node 版本。按 [项目规则](../../AGENTS.md) 查看问题日志并复核暂存区。

```powershell
pwsh -File scripts/Build.ps1 -Status
pwsh -File scripts/Build.ps1 -Message "说明本次实际改动或验证目的"
```

每个分支第 1 次成功构建只在本地提交。第 2 次推送到 GitHub 并核对哈希。仅官网 `main` 继续发布，成功补推也会触发。普通 `git push`、`npm run build`、工具仓库和 GitHub Pages 预览不会触发正式发布。

1. `scripts/deploy-vps.mjs` 从已核验的完整提交导出源码，在临时目录执行 `npm ci` 和正式站构建。固定 `SITE_URL=https://reedbench.20264096.xyz/` 及 `INDEX_SITE=true`，不受本地预览环境影响，也不覆盖工作目录的 `dist`。发布打包不增加构建次数。
2. 客户端仅上传公开静态文件，排除 Pages 的 `_headers`。服务器接收器持有排他锁，验证包的 SHA-256、文件路径、双语首页、站点地图和 GitHub 公开仓库的 main 哈希。未压缩 tar 上限 128 MiB，最多 4096 个条目。新增路由或资源类型时一并检查 `receive.py` 的允许列表和测试。
3. 通过后写入 `site/releases/<完整提交哈希>`，原子切换相对链接 `site/current`。客户端通过公网运行 `scripts/check-vps.mjs`，核对 HTTP 跳转、HTTPS、Cloudflare 响应、全部发布文件的内容及视频分段请求，再核验 GitHub 哈希。确认成功后保留新版本，历史版本留在服务器供回滚。
4. 接收器收到失败、断线或在 180 秒内没有收到确认，会恢复原链接。若进程被强制终止或主机掉电，下次接收时根据 `site/.pending` 恢复未确认的切换。不要手工删除该文件。

## 查看状态和重试

| 状态 | 操作 |
| --- | --- |
| 推送或远端核验失败 | `pwsh -File scripts/Build.ps1 -RetryPush`，核对通过后按分支继续。 |
| GitHub 已同步，VPS 发布或验收失败 | 排查 SSH、网络和 CDN 缓存后执行 `pwsh -File scripts/Build.ps1 -RetryDeploy`，从原提交重新生成正式包，不追加维护提交。 |
| HEAD 或远端已变化 | 不重放旧版本。新的 main 构建对核验通过后会替代待部署版本。 |

待处理状态保存在当前仓库的 Git 目录中，使用 `-Status` 查询。断线时若确认已到达服务器但客户端没有收到回复，重试会校验既有同名版本。若站点需要手动回滚，由管理员在没有发布任务且没有待确认切换时，核实目标目录后在 `/home/Reedbench` 执行 `ln -s releases/旧版本号 site/.rollback` 和 `mv -Tf site/.rollback site/current`，再复查中英文页面。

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
