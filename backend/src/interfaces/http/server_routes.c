#include "interfaces/http/server_routes.h"

#include "csilk/observability/admin.h"
#include "interfaces/http/controllers/account_controller.h"
#include "interfaces/http/controllers/admin_controller.h"
#include "interfaces/http/controllers/ai_controller.h"
#include "interfaces/http/controllers/ai_mcp_controller.h"
#include "interfaces/http/controllers/ai_memory_controller.h"
#include "interfaces/http/controllers/ai_news_controller.h"
#include "interfaces/http/controllers/ai_trace_controller.h"
#include "interfaces/http/controllers/asset_controller.h"
#include "interfaces/http/controllers/auth_controller.h"
#include "interfaces/http/controllers/cashflow_controller.h"
#include "interfaces/http/controllers/category_controller.h"
#include "interfaces/http/controllers/daily_expense_controller.h"
#include "interfaces/http/controllers/dca_controller.h"
#include "interfaces/http/controllers/file_controller.h"
#include "interfaces/http/controllers/holding_import_controller.h"
#include "interfaces/http/controllers/im_bot_controller.h"
#include "interfaces/http/controllers/im_bot_instance_controller.h"
#include "interfaces/http/controllers/import_export_controller.h"
#include "interfaces/http/controllers/import_rule_controller.h"
#include "interfaces/http/controllers/insight_controller.h"
#include "interfaces/http/controllers/ledger_controller.h"
#include "interfaces/http/controllers/market_controller.h"
#include "interfaces/http/controllers/mcp_server_controller.h"
#include "interfaces/http/controllers/notification_controller.h"
#include "interfaces/http/controllers/receipt_controller.h"
#include "interfaces/http/controllers/recurring_bill_controller.h"
#include "interfaces/http/controllers/report_controller.h"
#include "interfaces/http/controllers/scheduler_controller.h"
#include "interfaces/http/controllers/skill_controller.h"
#include "interfaces/http/controllers/sync_controller.h"
#include "interfaces/http/controllers/tag_controller.h"
#include "interfaces/http/controllers/task_controller.h"
#include "interfaces/http/controllers/transaction_controller.h"
#include "interfaces/http/controllers/transfer_controller.h"
#include "middlewares/jwt_middleware.h"

void
minefolio_server_register_routes(csilk_app_t* app)
{
    register_auth_routes(app);
    register_admin_routes(app);
    register_category_routes(app);
    register_asset_routes(app);
    register_account_routes(app);
    register_transaction_routes(app);
    register_daily_expense_routes(app);
    register_tag_routes(app);
    register_transfer_routes(app);
    register_report_routes(app);
    register_import_export_routes(app);
    register_ai_routes(app);
    register_file_routes(app);
    register_ai_trace_routes(app);
    register_market_routes(app);
    register_dca_routes(app);
    register_cashflow_routes(app);
    register_recurring_bill_routes(app);
    register_ledger_routes(app);
    register_import_rule_routes(app);
    register_receipt_routes(app);
    register_holding_import_routes(app);
    register_ai_mcp_routes(app);
    register_mcp_server_routes(app);
    register_skill_routes(app);
    register_ai_news_routes(app);
    register_im_bot_routes(app);
    register_im_bot_instance_routes(app);
    register_scheduler_routes(app);
    register_task_routes(app);
    register_insight_routes(app);
    register_ai_memory_routes(app);
    register_notification_routes(app);
    register_sync_routes(app);
    csilk_admin_serve_secure(app, "/csilk-admin", jwt_admin_middleware_wrapper);
}
