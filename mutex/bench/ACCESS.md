# v4.0.0 门锁授权与自动复锁测量

`access_report.py` 只读取已有 CSV，输出 JSON。它可以在树莓派或开发机上运行，使用 Python 3 标准库，不打开 GPIO，不发送开锁命令。以下命令均从仓库根目录执行。

## 测量范围

| 输入 | 能核对的内容 | 仍需独立验证的内容 |
| --- | --- | --- |
| `simulate` | 授权后的软件调度、自动复锁计时和退出处理 | 输出电平、锁舌动作 |
| `gpio` | 目标板上软件调用返回的时间和状态 | 电平变化、机械到位 |
| `gpio` 加独立仪器 CSV | 从实测驱动边沿到锁舌到位的时间 | 锁具保持力、门扇状态、实际安装环境中的可靠性 |

一次授权对应一次释放窗口。计时从本地认证策略完成授权开始，未包括按键消抖、指纹采集或识别时间。原有 [回放和系统监控](README.md) 单独测量这些软件路径。模拟数据和实机数据应分别归档。

## 树莓派隔离台架

1. 记录版本、板型、操作系统、内核、libgpiod 版本、电源、散热、CPU 调频策略和测试负载。按[设备构建说明](../../README.md#linux-device-build)重新构建主程序及全部模块。准备专用测试凭据和隔离台架，不连接在用的门或生产指纹库。
2. 先确认默认 `TEAM12_LOCK_MODE=off`，再在已具备测试条件的台架做 `simulate` 验证。模拟仅替换锁输出，门锁主程序仍会访问原有键盘、蜂鸣器、摄像头和指纹模块。仅检查离线分析器时直接执行下方单元测试。
3. 在启动门锁的环境中指定 `TEAM12_ACCESS_CSV`，选择私有目录内未使用的文件名。每种负载使用新目录。下列示例仅设置环境变量，不启动设备。

   ```sh
   umask 077
   run_dir="$(mktemp -d)"
   export TEAM12_ACCESS_CSV="$run_dir/access.csv"
   export TEAM12_LOCK_MODE=simulate
   export TEAM12_LOCK_POLICY=both
   export TEAM12_LOCK_HOLD_MS=3000
   ```

4. 用专用凭据观察各认证策略。分别记录预期授权次数、拒绝次数和实际输出。覆盖密码错误、未匹配指纹、管理操作、双因素顺序及超时、释放窗口内重复验证。确认拒绝不产生释放，重复验证不延长窗口。测试至少一轮完整自动复锁，另测释放中正常停机。不要将真实擦除操作纳入测试。
5. 仅在锁型号、驱动器规格、GPIO 芯片与线路、有效电平及保持时间均已核对的专用台架进行实体试验。`gpio` 模式要求显式指定 `TEAM12_LOCK_LINE`、`TEAM12_LOCK_ACTIVE`（`high` 或 `low`）、`TEAM12_LOCK_HOLD_MS`（100 至 10000 毫秒）。程序只支持单路通电释放、撤销后复锁的驱动接口。GPIO 使用 3.3 V 逻辑，不能直接驱动电机。参见[树莓派官方 GPIO 说明](https://www.raspberrypi.com/documentation/computers/raspberry-pi.html#gpio)。先用独立仪器确认启动、空闲和退出电平，再由台架负责人按设备规范验证实体动作、断电状态和机械应急释放。操作系统异常或突然断电时，软件无法保证执行停机写入。
6. 比较空闲、视频直播、报警与人脸分析并发等负载，使用相同板卡和相同测试顺序，重复并记录每组样本数。可在第二个终端对已运行的进程执行 `mutex/build/arm/team12_monitor PID 7201 1000 > system.csv`，将 PID 替换为目标进程号，每秒采样一次，持续约两小时。短测可降低采样次数。查看 CPU、RSS、温区 0 读数、CPU 0 频率及系统降频标记。确认温区来源，保留缺失值 `NA`。
7. 正常结束进程后收集导出文件。检查门锁日志中是否有输出故障、导出失败或截断提示。已有文件不会被覆盖。记录器最多保存 60,000 个事件，每个正常周期占 3 个事件，重试会占用额外空间。长测应分批进行。无新记录、进程异常退出或记录器溢出时，不应复用上一轮文件。

## 软件记录

表头为 `seq,mode,event,at_us,due_us,ok`。序号从 1 连续递增，每轮由 `grant` 开始，随后记录 `release`、到期 `relock` 或停机 `stop`。同一轮的 `due_us` 相同。两个时间字段均为相对进程单调时钟原点的微秒数。失败的输出操作记为 `ok=0`，包括因过期而跳过的释放。任何一次失败都保留在报告中，即使后续恢复成功。

```sh
python3 mutex/bench/access_report.py "$run_dir/access.csv" \
  --expected 20 --release-ms 100 --relock-ms 100 --cycles > "$run_dir/summary.json"
```

将 20 换成独立记录的预期授权次数。有完整周期从文件尾丢失时，只有额外的计数或外部记录才能发现。缺少 `--expected` 时工具只核对已提供的周期。两个时限默认为 100 毫秒，按单次样本判断，参数只影响离线报告。

- `release_latency_us` 统计成功释放动作返回时间减去授权时间。超过时限或迟至复锁期限才返回会标记异常。
- `relock_delta_us` 统计正常释放后，成功自动复锁返回时间减去计划期限。负值表示提前，超过复锁时限表示过晚。停机复锁单列为 `stop_count`，未成功释放时采取的恢复动作也不进入该分布。
- 各分布均提供样本数、最小值、最近秩 P95、P99 和最大值。少于 100 个样本时 P99 等于最大值。空分布的统计值为 `null`。结合 `output_failures`、`issue_counts` 和 `issues` 查看缺失或失败的轮次。`--cycles` 额外列出逐轮结果。

## 独立位置测量

使用独立记录装置同步采集释放和复锁驱动边沿，以及锁舌分别到达释放位、锁定位的反馈。用已核对的周期编号对应软件授权。表头如下。

```csv
seq,drive_release_us,unlocked_us,drive_relock_us,locked_us
```

四个时间戳均来自同一个外部时钟，使用非负整数微秒。每轮按时序保存一行。未检测到的边沿或到位反馈留空，不填入零、估算值或软件时间戳。保留原始仪器记录，独立检查是否出现授权之外的动作。分析器只能验证输入数据的一致性，不能鉴定测量来源。

```sh
python3 mutex/bench/access_report.py "$run_dir/access.csv" \
  --physical "$run_dir/position.csv" --expected 20 --cycles
```

`unlock_motion_us` 和 `lock_motion_us` 分别统计对应驱动边沿到到位反馈之间的时间。工具不会跨时钟做减法。默认不设机械动作时限。若已根据锁具规格确定两种动作共用的时限，可追加 `--feedback-ms` 与正整数毫秒值。模拟数据不能与外部测量混用。无独立测量时结果标明 `physical_data=not_measured`。

退出码 0 表示所选范围内的检查通过，1 表示数据格式、次序或读写异常，2 表示参数错误，3 表示发生失败、超时、缺失、授权总数不符或没有完整的定时复锁样本。退出码 0 不能替代实机验收。

## 无硬件自测

先运行 Python 单元测试。随后可用 CMake 单独构建测试程序，执行 100 个模拟授权和自动复锁周期，保持时间为每轮 100 毫秒。该程序用内存对象代替输出，直接向认证模块提交模拟验证结果，整个过程无需启动门锁主程序。

```sh
python3 -B -m unittest discover -s mutex/bench -p 'test_access_report.py' -v
cmake -S mutex -B mutex/build/tests -DBUILD_DEVICE=OFF -DBUILD_TESTING=ON
cmake --build mutex/build/tests --target access_controller_test
run_dir="$(mktemp -d)"
mutex/build/tests/access_controller_test --simulate "$run_dir/simulated.csv"
python3 mutex/bench/access_report.py "$run_dir/simulated.csv" --expected 100
```
