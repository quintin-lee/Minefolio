import { appendFileSync } from 'node:fs'
import type { Reporter } from 'vitest/reporters'

type TaskNode = {
  id: string
  name: string
  suite?: { name?: string }
  file?: { name?: string }
  result?: { state?: string; retryCount?: number }
  tasks?: TaskNode[]
}

/**
 * A CI-only retry keeps flaky tests green, so the retry itself must be visible.
 * Reports every test that needed at least one retry to the console and to the
 * GitHub Actions step summary (registered in the Vitest configs).
 */
class FlakyReporter implements Reporter {
  onFinished(files?: TaskNode[]): void {
    const lines: string[] = []
    const visit = (task: TaskNode, parent: string) => {
      const label = parent ? `${parent} > ${task.name}` : task.name
      const retries = task.result?.retryCount ?? 0
      if (retries >= 1) {
        lines.push(
          `[vitest-flaky] ${task.file?.name ?? ''} :: ${label} — failed ${retries + 1} attempt(s); final=${task.result?.state ?? 'unknown'}`,
        )
      }
      for (const child of task.tasks ?? []) visit(child, label)
    }
    // Start at the file's children: the file root already carries the path and
    // would otherwise appear twice in the label.
    for (const file of files ?? []) {
      for (const child of file.tasks ?? []) visit(child, '')
    }
    if (lines.length === 0) return

    const text = lines.join('\n')
    console.warn(text)
    const summary = process.env.GITHUB_STEP_SUMMARY
    if (summary) {
      appendFileSync(
        summary,
        `\n### Vitest flaky retries\n\n${lines.map((l) => `- ${l}`).join('\n')}\n`,
      )
    }
  }
}

export default FlakyReporter
