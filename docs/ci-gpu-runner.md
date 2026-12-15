# GPU CI runner

The shader compile-time check on an NVIDIA GPU (`.github/workflows/shader-compile-gpu.yml`) runs on a self-hosted runner: a Linux machine with an NVIDIA GPU that a maintainer registers for this repository. This page covers what the workflow does, how it is triggered, why it is set up that way, and how to register and remove the runner.

## What it does

It measures the cold pipeline compile time of every compute and ray tracing shader with `scripts/measure_shader_compile.py` on the NVIDIA driver, and compares the commit against its base branch. It does not build anything: it downloads the `.spv` files that the Build workflow's release job uploaded (the `rtx-shaders-spv` artifact) for the commit and for the newest `dev` build that is an ancestor of it. Shaders whose `.spv` did not change take the base's time. The table goes to the run's summary page and into the `shader-compile-times-gpu` artifact, and a budget breach fails the run. The hosted Build workflow runs the same comparison on Mesa lavapipe for the changed shaders of every pull request; this one adds real driver numbers for all of them.

The Build workflow must have finished its release job for the commit first.

## When the workflow runs

The workflow never starts on its own. It runs only when:

- a maintainer applies the `run-gpu-checks` label to a pull request, or
- a maintainer starts it by hand under Actions, Shader compile time (GPU), Run workflow, with the full SHA of a commit to measure. It is compared against `dev`.

Only people with triage or write access can apply labels or start workflows, so a pull request author cannot start it.

The labelled run measures the pull request's head commit as it was when the label was applied. To measure newer commits, remove the label and apply it again.

## Why it is set up this way

A self-hosted runner runs whatever the job runs, on your machine, with your user's rights. Code from a fork pull request must never run there. The workflow guards against that in five ways:

- The job never checks out or runs the pull request's code. Its scripts come from the base branch, and the pull request only supplies data: the `.spv` files its Build run produced on GitHub's hosted runners.
- It runs on `pull_request_target` with the `labeled` type, or `workflow_dispatch`, never on `pull_request` or `push`. With `pull_request_target`, the workflow file comes from the base branch, so a pull request cannot change what the job does by editing the workflow.
- The job runs only for the `run-gpu-checks` label, which only maintainers can apply. The `.spv` files still reach the NVIDIA driver's compiler, so apply the label only to pull requests you have read.
- The job's token can only read the repository and its workflow runs (`contents: read`, `actions: read`), and the checkout does not store it (`persist-credentials: false`), so the pull request's code cannot use it. The workflow uses no secrets.
- Runs queue one at a time on the runner (`concurrency`) and are never cancelled halfway.

One gap remains that the workflow file cannot close: any workflow in the repository can ask for the runner's labels, and a fork pull request runs the workflow files of its own branch on `pull_request`. A fork could add a workflow that targets the GPU runner. Close it in the repository settings before registering the runner:

1. Settings, Actions, General, Fork pull request workflows from outside collaborators: choose the option that requires approval for all outside collaborators.
2. Before approving a fork's workflow run, check that the pull request does not add or change anything under `.github/workflows/`.

If the repository belongs to an organization whose plan offers runner groups with workflow restrictions, register the runner in a group limited to this repository and to `shader-compile-gpu.yml` on `dev` instead of at the repository level. That closes the gap on GitHub's side.

## The machine

- Linux with an NVIDIA GPU and the proprietary driver, with Vulkan working (`vulkaninfo --summary` lists the GPU).
- Python 3.9 or newer, git, and the [GitHub CLI](https://cli.github.com/) (`gh`) on the runner user's `PATH`. The jobs use `gh` with the run's own token to download artifacts.
- A user account for the runner. A separate account without sudo rights keeps the runner away from your own files. The steps below assume one named `ghrunner`, and work the same with your own account.
- Enough free memory for the job next to whatever else runs on the machine. Do not run a game or a large build while a GPU check runs, as both the timings and the machine suffer.

## Register the runner

These steps register a repository-level runner, which only this repository can use. Registration needs a token from a repository admin. The token is valid for one hour and is only used once, by `config.sh`.

1. As the runner user, download the runner. Take the current Linux x64 version and its SHA-256 from the [actions/runner releases](https://github.com/actions/runner/releases):

   ```
   mkdir -p ~/actions-runner && cd ~/actions-runner
   curl -LO https://github.com/actions/runner/releases/download/v<version>/actions-runner-linux-x64-<version>.tar.gz
   echo "<sha256>  actions-runner-linux-x64-<version>.tar.gz" | sha256sum -c
   tar xzf actions-runner-linux-x64-<version>.tar.gz
   ```

2. Get a registration token: Settings, Actions, Runners, New self-hosted runner shows it in the `config.sh` command. With the GitHub CLI, an admin can also run `gh api -X POST repos/RemixProjGroup/dxvk-remix/actions/runners/registration-token --jq .token`.

3. Configure the runner with the `nvidia` label. GitHub adds `self-hosted`, `Linux` and `X64` on its own.

   ```
   ./config.sh --unattended --url https://github.com/RemixProjGroup/dxvk-remix --token <token> \
     --name "$(hostname)-nvidia" --labels nvidia --work _work
   ```

4. Run it as a systemd user service. Create `~/.config/systemd/user/github-runner.service`:

   ```
   [Unit]
   Description=GitHub Actions runner for RemixProjGroup/dxvk-remix
   After=network-online.target

   [Service]
   WorkingDirectory=%h/actions-runner
   ExecStart=%h/actions-runner/run.sh
   Restart=on-failure
   RestartSec=30
   # The runner finishes or abandons its job on SIGINT.
   KillSignal=SIGINT
   TimeoutStopSec=5min

   [Install]
   WantedBy=default.target
   ```

   Then enable it, and let it run without a login session:

   ```
   systemctl --user daemon-reload
   systemctl --user enable --now github-runner.service
   sudo loginctl enable-linger ghrunner
   ```

5. Check that Settings, Actions, Runners lists the runner as Idle with the labels `self-hosted`, `Linux`, `X64` and `nvidia`.

6. Create the `run-gpu-checks` label once, under Issues, Labels, or with `gh label create run-gpu-checks --repo RemixProjGroup/dxvk-remix --description "Maintainer: run the GPU shader checks on this pull request"`.

The runner's logs are in `journalctl --user -u github-runner` and in `~/actions-runner/_diag/`. Each job's checkout lives in `~/actions-runner/_work/` and is reused by the next job.

## Pause or remove the runner

- Pause: `systemctl --user stop github-runner.service`. Queued GPU runs wait until it is back.
- Remove: stop the service, then get a removal token (Settings, Actions, Runners, the runner, Remove) and run `./config.sh remove --token <token>` in `~/actions-runner`. Then `systemctl --user disable github-runner.service` and delete `~/actions-runner`.
