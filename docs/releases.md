# 发布公开固件

[发布工作流](../.github/workflows/release-kv-app.yml) 在推送新版本标签时构建 Kindle Voyage 的 ARM 程序。使用 `v主版本.次版本.修订号`，每段为 0 到 999，不加多余的前导零。

```sh
git tag v1.2.3
git push origin refs/tags/v1.2.3
```

启用 GitHub Actions 即可。发布任务使用内置的 `GITHUB_TOKEN`，工作流已声明 `contents: write` 权限，无需配置额外凭据。

公开安装包是 `kindle-voyage-calendar-<版本>.zip`，里面有 `kv-app`、`calendar.conf.example`、中英文 README、`deploy/` 和许可证。将 ZIP 和同名 `.zip.sha256` 校验文件下载到同一目录，运行 `sha256sum -c kindle-voyage-calendar-v1.2.3.zip.sha256` 校验整个 ZIP。解压后按 [README](../README_CN.md#在-kindle-上试跑) 安装。
