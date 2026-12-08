import { API, SKIP_DESCRIPTION, traffic } from './env';
import { expect, signInToAnalytics, SKIP_SUITE, test } from './fixtures';

/**
 * Smoke test of the dashboard (Task 09.0/01): sign in through the login
 * form, land on `/admin/dashboard`, see metrics that are the server's.
 *
 * One test, on the analytics backend (the one with real redirects, so the
 * cards are populated). This is the "does the main path work at all"
 * check; everything about the dashboard in depth - series, charts, ranges,
 * buckets, the empty range, a spent budget - is `analytics-overview.spec.ts`.
 */

test.skip(SKIP_SUITE, SKIP_DESCRIPTION);

const OVERVIEW = `${API}/analytics/overview`;
const countFormat = new Intl.NumberFormat('en-US');

interface Overview {
  totals: Record<string, number>;
}

test('smoke: login lands on the dashboard, which shows the metrics of the API', async ({
  page,
}) => {
  const answered = page.waitForResponse(
    (response) =>
      new URL(response.url()).pathname === OVERVIEW &&
      response.status() === 200,
  );
  // Fills the login form and waits for /admin/dashboard and its heading.
  await signInToAnalytics(page);
  const { totals } = (await (await answered).json()) as Overview;

  const metric = (name: string) =>
    page.getByRole('group', { name, exact: true }).getByTestId('metric-value');
  // Whatever the server counted - a number, zero included - is on the card.
  for (const [name, key] of [
    ['Total redirects', 'redirects'],
    ['Successful redirects', 'successful_redirects'],
    ['Failed redirects', 'failed_redirects'],
  ] as const) {
    expect(typeof totals[key], `totals.${key}`).toBe('number');
    await expect(metric(name)).toHaveAttribute(
      'title',
      countFormat.format(totals[key] ?? Number.NaN),
    );
  }
  // Not scoped to a range, so known exactly: the links the setup seeded.
  await expect(metric('Active URL pairs')).toHaveAttribute(
    'title',
    countFormat.format(traffic().activeLinks),
  );
  await expect(page.getByRole('alert')).toHaveCount(0);
});
