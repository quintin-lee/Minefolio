import { readFileSync } from 'node:fs'
import { resolve } from 'node:path'

const read = (rel: string) => readFileSync(resolve(process.cwd(), rel), 'utf8')

/** Global design-system CSS: index.css entry plus every partial it imports, in order. */
export function readGlobalCss(): string {
  const entry = read('src/styles/index.css')
  const partials = [...entry.matchAll(/@import\s+'\.\/([^']+)'/g)].map((m) =>
    read(`src/styles/${m[1]}`),
  )
  return [entry, ...partials].join('\n')
}

/** Chat workspace CSS (scoped partials shared by Chat.vue and components/chat/*). */
export function readChatCss(): string {
  return ['shell', 'messages', 'input'].map((n) => read(`src/styles/chat/chat-${n}.css`)).join('\n')
}
