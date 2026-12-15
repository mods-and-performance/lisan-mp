# Built-in jobs (`lisan-jobs`)

VI:MP ships jobs, duty toggles, and payroll at `server/builtin/lisan-jobs`. Enable with:

```cfg
set vimp_db "server.sqlite"
ensure lisan-jobs
ensure lisan-mdt
```

`oxmysql` starts automatically. Job rows live in the same SQLite file as the economy when `vimp_db` is set.

## Jobs and grades

Configured in `server/builtin/lisan-jobs/config.lua`:

| Job | Grades (label → bank salary per pay period) |
|---|---|
| `unemployed` | Freelancer ($0) |
| `police` | Cadet ($450) … Lieutenant ($1050) |
| `mechanic` | Trainee ($300) … Master ($700) |
| `taxi` | Driver ($350), Senior Driver ($500) |

Each grade has a display label and a nonnegative salary.

## Commands

| Command | Who | Action |
|---|---|---|
| `/duty` | Everyone | Toggle on/off duty for your current job |
| `/setjob <id> <job> <grade>` | ACE `command.setjob` | Set an online player's job and grade (forces off duty) |

Example ACE:

```cfg
add_ace group.admin command.setjob allow
```

## Paychecks

On-duty players receive their grade salary into **bank** every `jobs_pay_interval_minutes` (default **15**, from `Config.PayIntervalMinutes`). Each deposit uses a stable economy request id `jobs:pay:<account>:<period>` so retries do not double-pay.

## Persistence

Table `player_jobs` stores `account` (license without prefix, or `name:<name>`), `job`, `grade`, and `on_duty`. Loaded on `playerJoining`; updated when job or duty changes.

## Exports (server)

| Export | Purpose |
|---|---|
| `GetJob(playerId)` | `{ name, label, grade, gradeLabel, onDuty, salary, playerId }` |
| `SetJob(playerId, job, grade)` | Persist and fire `jobChanged` |
| `IsOnDuty(playerId)` | Boolean |
| `GetPlayersWithJob(jobName, onDutyOnly?)` | List of server ids |
| `ValidateSetJob(job, grade)` | Validation helper (tests) |
| `BuildPaycheckRequestId(account, period)` | Paycheck idempotency helper (tests) |
| `RegisterJob(name, label, grades?)` | Add a job at runtime (lisan-business: `business:<id>`, salary 0: the business pays). Memory only; the owner registers again when lisan-jobs restarts |
| `UnregisterJob(name)` | Remove a runtime job |

## Events

- `jobChanged` — `(playerId, jobTable)`
- `dutyChanged` — `(playerId, onDuty)`

## Security

Clients cannot set jobs or duty. `/setjob` is ACE-gated; exports are for trusted server resources.