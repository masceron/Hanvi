export interface DriveTiming {
  step: string
  ms: number
  details?: DriveTiming[]
}

export async function timeDriveStep<T>(timings: DriveTiming[], step: string, run: () => T | Promise<T>): Promise<T> {
  const start = performance.now()
  try {
    return await run()
  } finally {
    timings.push({ step, ms: performance.now() - start })
  }
}
