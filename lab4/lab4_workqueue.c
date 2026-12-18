#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/workqueue.h>
#include <linux/slab.h>
#include <linux/delay.h>
#include <linux/random.h>
#include <linux/init.h>
#include <linux/err.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <linux/uaccess.h>
#include <linux/mutex.h>
#include <linux/list.h>
#include <linux/idr.h>
#define LAB_WORK_COUNT          5       
#define LAB_STAGES_MIN          2
#define LAB_STAGES_MAX          5
#define LAB_QUEUE_NAME          "tsulab_queue"
#define LAB_QUEUE_MAX_ACTIVE    2
#define PROC_NAME               "tsulab"
#define CMD_BUF_SIZE            128
enum lab_work_state {
    LAB_STATE_QUEUED = 0,
    LAB_STATE_RUNNING,
    LAB_STATE_COMPLETED,
    LAB_STATE_CANCELLED,
};
struct lab_work {
    struct work_struct work;
    struct list_head node;         
    unsigned int id;
    unsigned int stages;
    unsigned int completed;
    atomic_t cancelled;          
    enum lab_work_state state;
    struct mutex lock;             
};
static struct workqueue_struct *lab_queue;
static LIST_HEAD(lab_work_list);    
static DEFINE_MUTEX(lab_list_lock); 
static atomic_t lab_next_id = ATOMIC_INIT(0);
static bool module_exiting = false;
static struct proc_dir_entry *lab_proc_entry;
static void lab_work_handler(struct work_struct *work)
{
    struct lab_work *item = container_of(work, struct lab_work, work);
    unsigned int stage;

    mutex_lock(&item->lock);
    item->state = LAB_STATE_RUNNING;
    mutex_unlock(&item->lock);

    pr_info("lab4: work %u started (stages=%u)\n", item->id, item->stages);

    for (stage = 0; stage < item->stages; ++stage) {
        if (atomic_read(&item->cancelled) || module_exiting) {
            mutex_lock(&item->lock);
            item->state = LAB_STATE_CANCELLED;
            mutex_unlock(&item->lock);
            pr_info("lab4: work %u cancelled at stage %u/%u\n",
                    item->id, stage + 1, item->stages);
            return;
        }

        pr_info("lab4: work %u: stage %u/%u\n",
                item->id, stage + 1, item->stages);

        msleep(1000);

        mutex_lock(&item->lock);
        item->completed = stage + 1;
        mutex_unlock(&item->lock);
    }

    mutex_lock(&item->lock);
    item->state = LAB_STATE_COMPLETED;
    mutex_unlock(&item->lock);

    pr_info("lab4: work %u finished (completed=%u/%u)\n",
            item->id, item->completed, item->stages);
}
static struct lab_work *lab_create_work(unsigned int stages)
{
    struct lab_work *item;

    item = kmalloc(sizeof(*item), GFP_KERNEL);
    if (!item)
        return NULL;
    item->id = atomic_inc_return(&lab_next_id) - 1;
    item->stages = stages;
    item->completed = 0;
    atomic_set(&item->cancelled, 0);
    item->state = LAB_STATE_QUEUED;
    mutex_init(&item->lock);
    INIT_LIST_HEAD(&item->node);
    INIT_WORK(&item->work, lab_work_handler);
    return item;
}
static int lab_queue_work(struct lab_work *item)
{
    bool queued;
    mutex_lock(&lab_list_lock);
    if (module_exiting) {
        mutex_unlock(&lab_list_lock);
        return -EBUSY;
    }
    list_add_tail(&item->node, &lab_work_list);
    mutex_unlock(&lab_list_lock);
    queued = queue_work(lab_queue, &item->work);
    if (!queued)
        pr_warn("lab4: work %u was not queued\n", item->id);
    else
        pr_info("lab4: work %u queued (stages=%u)\n", item->id, item->stages);
    return 0;
}
static int lab_proc_show(struct seq_file *m, void *v)
{
    struct lab_work *item;
    seq_printf(m, "id\tstages\tcompleted\tstate\n");
    mutex_lock(&lab_list_lock);
    list_for_each_entry(item, &lab_work_list, node) {
        const char *state_str;
        mutex_lock(&item->lock);
        switch (item->state) {
        case LAB_STATE_QUEUED:    state_str = "queued";    break;
        case LAB_STATE_RUNNING:   state_str = "running";   break;
        case LAB_STATE_COMPLETED: state_str = "completed"; break;
        case LAB_STATE_CANCELLED: state_str = "cancelled"; break;
        default:                  state_str = "unknown";   break;
        }
        seq_printf(m, "%u\t%u\t%u\t%s\n",
                   item->id, item->stages, item->completed, state_str);
        mutex_unlock(&item->lock);
    }
    mutex_unlock(&lab_list_lock);
    return 0;
}
static int lab_proc_open(struct inode *inode, struct file *file)
{
    return single_open(file, lab_proc_show, NULL);
}
static ssize_t lab_proc_write(struct file *file, const char __user *buf,
                              size_t count, loff_t *ppos)
{
    char kbuf[CMD_BUF_SIZE];
    char cmd[32];
    unsigned int arg;
    int ret;

    if (count >= CMD_BUF_SIZE)
        return -EINVAL;
    if (copy_from_user(kbuf, buf, count))
        return -EFAULT;
    kbuf[count] = '\0';

    ret = sscanf(kbuf, "%31s %u", cmd, &arg);
    if (ret < 1)
        return -EINVAL;

    if (strcmp(cmd, "start") == 0 && ret == 2) {
        unsigned int n = arg, i;
        if (n == 0 || n > 64) {
            pr_warn("lab4: invalid start count %u\n", n);
            return -EINVAL;
        }
        for (i = 0; i < n; ++i) {
            unsigned int stages = LAB_STAGES_MIN +
                (get_random_u32() % (LAB_STAGES_MAX - LAB_STAGES_MIN + 1));
            struct lab_work *item = lab_create_work(stages);
            if (!item) {
                pr_err("lab4: failed to create work\n");
                break;
            }
            if (lab_queue_work(item)) {
                kfree(item);
                break;
            }
        }
        pr_info("lab4: started %u new works via /proc\n", i);
        return count;
    } else if (strcmp(cmd, "cancel") == 0 && ret == 2) {
        struct lab_work *item;
        bool found = false;
        mutex_lock(&lab_list_lock);
        list_for_each_entry(item, &lab_work_list, node) {
            if (item->id == arg) {
                atomic_set(&item->cancelled, 1);
                found = true;
                break;
            }
        }
        mutex_unlock(&lab_list_lock);
        if (!found) {
            pr_warn("lab4: cancel: work %u not found\n", arg);
            return -ENOENT;
        }
        pr_info("lab4: cancel requested for work %u\n", arg);
        return count;
    } else if (strcmp(cmd, "flush") == 0) {
        flush_workqueue(lab_queue);
        pr_info("lab4: flush requested via /proc\n");
        return count;
    } else if (strcmp(cmd, "status") == 0) {
        return count;
    }

    pr_warn("lab4: unknown command '%s'\n", cmd);
    return -EINVAL;
}

static const struct proc_ops lab_proc_ops = {
    .proc_open    = lab_proc_open,
    .proc_read    = seq_read,
    .proc_lseek   = seq_lseek,
    .proc_release = single_release,
    .proc_write   = lab_proc_write,
};
static int __init lab4_init(void)
{
    int i;
    unsigned int stages;

    pr_info("lab4: module loading\n");

    lab_queue = alloc_workqueue(LAB_QUEUE_NAME, WQ_UNBOUND,
                                LAB_QUEUE_MAX_ACTIVE);
    if (!lab_queue) {
        pr_err("lab4: failed to allocate workqueue\n");
        return -ENOMEM;
    }
    pr_info("lab4: workqueue '%s' created (max_active=%d)\n",
            LAB_QUEUE_NAME, LAB_QUEUE_MAX_ACTIVE);

    lab_proc_entry = proc_create(PROC_NAME, 0666, NULL, &lab_proc_ops);
    if (!lab_proc_entry) {
        pr_err("lab4: failed to create /proc/%s\n", PROC_NAME);
        destroy_workqueue(lab_queue);
        lab_queue = NULL;
        return -ENOMEM;
    }
    pr_info("lab4: /proc/%s created\n", PROC_NAME);
    for (i = 0; i < LAB_WORK_COUNT; ++i) {
        struct lab_work *item;
        stages = LAB_STAGES_MIN +
            (get_random_u32() % (LAB_STAGES_MAX - LAB_STAGES_MIN + 1));
        item = lab_create_work(stages);
        if (!item) {
            pr_err("lab4: failed to create work %d\n", i);
            break;
        }
        if (lab_queue_work(item)) {
            kfree(item);
            break;
        }
    }

    pr_info("lab4: module loaded, %d works queued\n", LAB_WORK_COUNT);
    return 0;
}
static void __exit lab4_exit(void)
{
    struct lab_work *item, *tmp;

    pr_info("lab4: module unloading\n");
    if (lab_proc_entry) {
        remove_proc_entry(PROC_NAME, NULL);
        lab_proc_entry = NULL;
        pr_info("lab4: /proc/%s removed\n", PROC_NAME);
    }

    mutex_lock(&lab_list_lock);
    module_exiting = true;
    mutex_unlock(&lab_list_lock);
    if (lab_queue) {
        pr_info("lab4: flushing workqueue...\n");
        flush_workqueue(lab_queue);
        pr_info("lab4: workqueue flushed\n");
    }
    mutex_lock(&lab_list_lock);
    list_for_each_entry(item, &lab_work_list, node) {
        atomic_set(&item->cancelled, 1);
        cancel_work_sync(&item->work);
    }
    mutex_unlock(&lab_list_lock);
    mutex_lock(&lab_list_lock);
    list_for_each_entry_safe(item, tmp, &lab_work_list, node) {
        mutex_lock(&item->lock);
        if (item->state == LAB_STATE_COMPLETED)
            pr_info("lab4: work %u completed all %u stages\n",
                    item->id, item->stages);
        else
            pr_info("lab4: work %u cancelled (completed %u/%u stages)\n",
                    item->id, item->completed, item->stages);
        mutex_unlock(&item->lock);
        list_del(&item->node);
        mutex_destroy(&item->lock);
        kfree(item);
    }
    mutex_unlock(&lab_list_lock);
    if (lab_queue) {
        destroy_workqueue(lab_queue);
        lab_queue = NULL;
        pr_info("lab4: workqueue destroyed\n");
    }

    pr_info("lab4: module unloaded, all resources released\n");
}

module_init(lab4_init);
module_exit(lab4_exit);

MODULE_LICENSE("GPL");
MODULE_AUTHOR("Lab4");
MODULE_DESCRIPTION("Workqueue lab with berserk mode: /proc/tsulab");
