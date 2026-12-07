import os
import sys
import time
import unittest

CURRENT_DIR = os.path.dirname(__file__)
LINK_MGMT_DIR = os.path.abspath(os.path.join(CURRENT_DIR, "..", "link_management"))
if LINK_MGMT_DIR not in sys.path:
    sys.path.insert(0, LINK_MGMT_DIR)

from link_management_common import LinkManagementIntegrationBase, create_link, request
class AnalyticsRedirectSuccessEvent(LinkManagementIntegrationBase):
    port = 38321
    def test_success_updates_stats(self):
        status,_,_=create_link(self.port,"anx01","https://example.com")
        self.assertEqual(201,status)
        status,_,_=request(self.port,"GET","/anx01"); self.assertEqual(302,status)
        now = int(time.time())
        # Bounded +-1h window: keeps the span under the T-76 10,000-bucket
        # cap (04.0/03) while still bracketing the just-recorded event.
        stats_target = (
            f"/api/v1/links/anx01/stats?from={now - 3600}&to={now + 3600}&bucket=hour"
        )
        # The click event is drained to the stats store by the background
        # AnalyticsWorker, so the count is eventually (not immediately) 1. Under
        # heavy parallel CTest load the worker can lag the redirect response;
        # poll to convergence instead of reading once (the prior single read
        # raced the worker and flaked under contention). No blind sleep: we stop
        # as soon as the event is visible.
        payload = ""
        for _ in range(50):
            status,payload,_=request(self.port,"GET",stats_target)
            self.assertEqual(200,status)
            if '"total_attempts":1' in payload:
                break
            time.sleep(0.1)
        self.assertIn('"slug":"anx01"',payload)
        self.assertIn('"total_attempts":1',payload)
if __name__=='__main__': unittest.main()
