#ifndef CK_TASKS_CTRL_H
#define CK_TASKS_CTRL_H

#include "../shared/session_utils.h"
#include "ck-tasks-ui.h"

typedef struct TasksController TasksController;

TasksController *tasks_ctrl_create(TasksUi *ui, SessionData *session_data);
void tasks_ctrl_destroy(TasksController *ctrl);
void tasks_ctrl_handle_viewport_change(TasksController *ctrl);
void tasks_ctrl_set_selected_process_index(TasksController *ctrl, int index);
void tasks_ctrl_set_selected_application(TasksController *ctrl, int index);
void tasks_ctrl_set_show_disabled_services(TasksController *ctrl, Boolean show_disabled);
void tasks_ctrl_request_service_action(TasksController *ctrl, const char *service_name, const char *action);
void tasks_ctrl_publish_state(TasksController *ctrl);

#endif /* CK_TASKS_CTRL_H */
