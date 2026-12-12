#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/printk.h>
#include <linux/proc_fs.h>
#include <linux/uaccess.h>
#include <linux/version.h>
#include <linux/time.h>
#include <linux/timekeeping.h>
#define PROC_NAME "tsulab"
#define PROC_PERMS 0644
static struct proc_dir_entry *proc_file;
static ssize_t procfile_read(struct file *file, char __user *buffer,
                             size_t buffer_length, loff_t *offset)
{
    char message[64];
    size_t length;
    time64_t now;
    time64_t target;
    s64 seconds_left;
    if (*offset != 0)
        return 0;
    now = ktime_get_real_seconds();
    target = 1577836800 + (time64_t)2557 * 86400;
    seconds_left = target - now;
    if (seconds_left < 0)
        seconds_left = 0;
    length = snprintf(message, sizeof(message),
                      "Seconds until 2027-01-01 00:00:00 UTC: %lld\n",
                      (long long)seconds_left);

    if (length > buffer_length)
        length = buffer_length;
    if (copy_to_user(buffer, message, length))
        return -EFAULT;
    *offset += length;
    return length;
}

#if LINUX_VERSION_CODE >= KERNEL_VERSION(5, 6, 0)
static const struct proc_ops proc_file_ops = {
    .proc_read = procfile_read,
};
#else
static const struct file_operations proc_file_ops = {
    .read = procfile_read,
};
#endif

static int __init tsulab_init(void)
{
    pr_info("Welcome to the Tomsk State University\n");

    proc_file = proc_create(PROC_NAME, PROC_PERMS, NULL, &proc_file_ops);
    if (!proc_file)
        return -ENOMEM;

    return 0;
}

static void __exit tsulab_exit(void)
{
    if (proc_file)
        proc_remove(proc_file);

    pr_info("Tomsk State University forever!\n");
}

module_init(tsulab_init);
module_exit(tsulab_exit);

MODULE_LICENSE("GPL");
MODULE_AUTHOR("Student");
MODULE_DESCRIPTION("TSU lab module with /proc/tsulab counter");
