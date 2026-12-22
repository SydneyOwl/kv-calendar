# 发布公开固件

[发布工作流](../.github/workflows/release-kv-app.yml) 在推送新版本标签时构建 Kindle Voyage 的 ARM 程序。使用 `v主版本.次版本.修订号`，每段为 0 到 999，不加多余的前导零。

```sh
git tag v1.2.3
git push origin refs/tags/v1.2.3
```

启用 GitHub Actions 即可。发布任务使用内置的 `GITHUB_TOKEN`，工作流已声明 `contents: write` 权限，无需配置额外凭据。

GitHub Release 附带 `kv-app` 和 `kv-app.sha256`。将两个附件下载到同一目录后，可用 `sha256sum -c kv-app.sha256` 校验。安装时按 [README](../README_CN.md#在-kindle-上试跑) 恢复执行权限。
