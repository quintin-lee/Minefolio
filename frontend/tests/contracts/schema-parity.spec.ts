import { describe, it, expect } from 'vitest'
import fs from 'node:fs'
import path from 'node:path'
import initSqlJs from 'sql.js'
import { LOCAL_SCHEMA, TABLE_COLUMNS } from '@/db/schema'

// Mobile-only local sync timestamp column documented in src/db/schema.ts.
// Backend tables that already have an updated_at column omit themselves here.
const MOBILE_ONLY_COLUMNS: Record<string, Set<string>> = {
  categories: new Set(['updated_at']),
  transactions: new Set(['updated_at']),
  transfers: new Set(['updated_at']),
  tags: new Set(['updated_at']),
}

function listColumns(db: { exec: (sql: string) => Array<{ values: unknown[][] }> }, table: string) {
  const res = db.exec(`PRAGMA table_info(${table})`)
  if (!res.length) return []
  return res[0].values.map((row) => String(row[1]))
}

describe('offline SQLite schema parity with backend migrations', () => {
  it('matches backend migrated SQLite tables and columns for every synced table', async () => {
    const wasmBinary = fs.readFileSync(
      path.resolve(process.cwd(), 'node_modules/sql.js/dist/sql-wasm.wasm'),
    )
    const SQL = await initSqlJs({ wasmBinary })

    const backendDb = new SQL.Database()
    const migDir = path.resolve(process.cwd(), '../backend/sql/migrations/sqlite')
    const migFiles = fs
      .readdirSync(migDir)
      .filter((name) => /^V\d+.*\.sql$/.test(name))
      .sort()
    expect(migFiles.length).toBeGreaterThan(0)

    for (const file of migFiles) {
      backendDb.run(fs.readFileSync(path.join(migDir, file), 'utf8'))
    }

    const mobileDb = new SQL.Database()
    mobileDb.run(LOCAL_SCHEMA)

    try {
      for (const [table, declaredCols] of Object.entries(TABLE_COLUMNS)) {
        const mobileCols = listColumns(mobileDb, table)
        const backendCols = listColumns(backendDb, table)

        expect(mobileCols, `mobile LOCAL_SCHEMA missing table ${table}`).not.toEqual([])
        expect(backendCols, `backend migrations missing table ${table}`).not.toEqual([])
        expect(mobileCols, `mobile ${table} must include __deleted`).toContain('__deleted')

        const mobileOnly = MOBILE_ONLY_COLUMNS[table] ?? new Set<string>()
        for (const col of declaredCols) {
          expect(mobileCols, `mobile ${table} missing column ${col}`).toContain(col)
          if (!mobileOnly.has(col)) {
            expect(
              backendCols,
              `backend ${table} missing synced column ${col} declared in TABLE_COLUMNS`,
            ).toContain(col)
          }
        }
      }
    } finally {
      backendDb.close()
      mobileDb.close()
    }
  })
})
