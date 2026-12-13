/*
 * 电子密码锁主程序（STC89C52/AT89C52，12 MHz 晶振）
 *
 * 硬件连接：
 *   P0       LCD1602 的 8 位数据口 D0~D7
 *   P1       4×4 矩阵键盘，高 4 位接行线，低 4 位接列线
 *   P2       输出当前按键编号，便于仿真观察
 *   P3.0     蜂鸣器
 *   P3.1~3.3 LCD1602 的 RS、RW、EN 控制端
 *   P3.4     开锁指示灯，低电平点亮
 *
 * 主要功能：4 位密码开锁、错误报警、连续错 3 次锁定 10 秒、
 *           开锁后修改密码、恢复默认密码 1234、退格、清空和重新上锁。
 * 定时器分配：定时器 0 用于锁定倒计时，定时器 1 用于毫秒延时。
 */
#include <reg52.h>
#include <intrins.h>

/* 8051 的 int 为 16 位，使用别名明确变量的数据宽度。 */
typedef unsigned char u8;
typedef unsigned int u16;

/* 外设引脚定义。 */
sbit buzzer = P3^0;
sbit lcd_rs = P3^1;
sbit lcd_rw = P3^2;
sbit lcd_en = P3^3;
sbit unlock_led = P3^4;

/* 功能键编号与矩阵键盘的扫描值一致，0~9 留给数字键。 */
#define SET_KEY 10       /* 修改密码 */
#define DEFAULT_KEY 11   /* 恢复默认密码 */
#define LOCK_KEY 12      /* 重新上锁 */
#define CLEAR_KEY 13     /* 清空本次输入 */
#define DELETE_KEY 14    /* 删除最后一位 */
#define ENTER_KEY 15     /* 确认 */
#define NO_KEY 255       /* 未检测到有效按键 */
#define DEFAULT_PIN 1234 /* 上电及恢复出厂时的默认密码 */

/* opened：开锁状态；setting：修改密码状态。 */
static bit opened, setting;
/* digits：已输入位数；errors：连续输错次数。 */
static u8 digits, errors;
/* entered：当前输入；password：已保存的 4 位密码。 */
static u16 entered, password = DEFAULT_PIN;
/* seconds 由中断修改、主程序读取，因此使用 volatile。 */
static volatile u8 seconds;
/* ticks 累计定时器 0 的溢出次数，20 次为 1 秒。 */
static u8 ticks;

/*
 * 毫秒延时函数。
 * 12 MHz 晶振下机器周期为 1 us；初值 0xFC18 距离溢出为 1000，
 * 所以定时器 1 每次溢出约为 1 ms。本函数采用查询方式，不开启中断。
 */
static void delay_ms(u16 count)
{
    while (count--) {
        TH1 = 0xfc;
        TL1 = 0x18;
        TF1 = 0;
        TR1 = 1;
        while (!TF1) {}
        TR1 = 0;
    }
}

/*
 * 向 LCD1602 写一个字节。
 * data_mode = 0：value 为命令；data_mode = 1：value 为显示数据。
 * EN 由高到低跳变时，LCD 锁存 RS 和 P0 上的数据。
 */
static void lcd_write(bit data_mode, u8 value)
{
    lcd_rs = data_mode;
    P0 = value;
    lcd_en = 1;
    _nop_();
    lcd_en = 0;
    delay_ms(2);             /* 等待 LCD 完成内部操作 */
}

/* 先设置 DDRAM 地址，再把 code 区中的字符串逐个写入 LCD。 */
static void lcd_text(u8 address, char code *message)
{
    lcd_write(0, address);
    while (*message) lcd_write(1, *message++);
}

/* 刷新主界面：第一行显示当前模式，第二行显示开锁状态和错误次数。 */
static void screen(void)
{
    unlock_led = !opened;    /* 开锁时输出低电平，点亮指示灯 */
    lcd_write(0, 1);         /* 清屏并令光标回到起始位置 */
    if (setting) {
        lcd_text(0x80, "New password:");
        lcd_text(0xca, "SET");
    } else {
        lcd_text(0x80, "Input password:");
        if (opened) lcd_text(0xca, "OK");
        else lcd_text(0xca, "NO");
        if (errors) {
            lcd_text(0xcd, "E");
            lcd_write(1, '0' + errors);
        }
    }
}

/* 只清除输入内容，不改变密码、开锁状态或错误次数。 */
static void clear_input(void)
{
    digits = 0;
    entered = 0;
}

/* 清屏显示一条提示，保留约 800 ms 后由调用者刷新界面。 */
static void notice(char code *message)
{
    lcd_write(0, 1);
    lcd_text(0x80, message);
    delay_ms(800);
}

/* 反复翻转蜂鸣器引脚，产生一段报警声。 */
static void alarm(void)
{
    u8 i;
    for (i = 0; i < 160; ++i) {
        buzzer = !buzzer;
        delay_ms(1);
    }
}

/*
 * 将 4 位行/列电平转换为 0~3 的序号。
 * 0111、1011、1101、1110 分别对应第 0、1、2、3 条线被拉低；
 * 多键同时按下或电平无效时返回 NO_KEY。
 */
static u8 decode_line(u8 lines)
{
    switch (lines) {
    case 7: return 0;
    case 11: return 1;
    case 13: return 2;
    case 14: return 3;
    default: return NO_KEY;
    }
}

/*
 * 行列反转法扫描 4×4 矩阵键盘。
 * 先读取列，再交换输入/输出方向读取行，最后合成按键编号：
 * 编号 = 行号 × 4 + 列号。函数会等待按键松开，避免一次按下被重复处理。
 */
static u8 read_key(void)
{
    u8 row, col;
    P1 = 0x0f;               /* 高 4 位输出低电平，低 4 位列线置高 */
    _nop_();
    if (P1 == 0x0f) return NO_KEY;
    delay_ms(12);            /* 按下消抖 */
    col = decode_line(P1 & 0x0f);
    P1 = 0xf0;               /* 反转扫描方向，读取高 4 位行线 */
    _nop_();
    row = decode_line(P1 >> 4);
    P1 = 0x0f;
    while (P1 != 0x0f) {}    /* 等待所有按键释放 */
    delay_ms(12);            /* 松开消抖 */
    if (col == NO_KEY || row == NO_KEY) return NO_KEY;
    return row * 4 + col;
}

/*
 * 定时器 0 中断：初值 0x3CB0 对应 50 ms 溢出一次。
 * 每 20 次中断将剩余秒数减 1；减到 0 后停止定时器。
 */
void timer0_isr(void) interrupt 1
{
    TH0 = 0x3c;
    TL0 = 0xb0;
    if (++ticks == 20) {
        ticks = 0;
        if (--seconds == 0) TR0 = 0;
    }
}

/* 连续输错 3 次后进入 10 秒锁定，期间主循环停留在此函数，不处理键盘。 */
static void timed_lock(void)
{
    u8 shown = 255, left;    /* shown 记录上一次显示的秒数，避免重复刷新 */
    lcd_write(0, 1);
    lcd_text(0x80, "System Locked!");
    lcd_text(0xc0, "Wait: 10s");
    seconds = 10;
    ticks = 0;
    TH0 = 0x3c;
    TL0 = 0xb0;
    TF0 = 0;
    TR0 = 1;
    while ((left = seconds) != 0) {
        if (shown != left) {
            shown = left;
            lcd_write(0, 0xc6);       /* 只更新“Wait: ”后的两个数字 */
            lcd_write(1, left == 10 ? '1' : '0');
            lcd_write(1, '0' + left % 10);
        }
    }
    errors = 0;              /* 锁定结束后重新允许 3 次尝试 */
    screen();
    P1 = 0x0f;
    _nop_();
    while (P1 != 0x0f) {}    /* 若按键一直被按住，等待释放后再返回 */
}

/* 根据按键编号完成数字输入或功能操作，并在需要时更新显示和状态。 */
static void handle_key(u8 k)
{
    if (k < 10) {
        /* 最多接收 4 位，多余数字直接忽略；输入依次显示在第二行前 4 列。 */
        if (digits < 4) {
            lcd_write(0, 0xc0 + digits++);
            lcd_write(1, '0' + k);
            entered = entered * 10 + k;
        }
        return;
    }
    switch (k) {
    case SET_KEY:
    case DEFAULT_KEY:
        /* 修改密码和恢复默认密码都必须在已开锁状态下操作。 */
        if (!opened) {
            alarm();
            notice("Unlock First!");
        } else if (k == SET_KEY) {
            setting = 1;
        } else {
            password = DEFAULT_PIN;
            opened = setting = 0;     /* 恢复默认密码后重新上锁 */
            unlock_led = 1;
            notice("Default: 1234");
        }
        break;
    case LOCK_KEY:
        opened = setting = 0;
        break;
    case CLEAR_KEY:
        /* 本分支无需单独处理，switch 后的公共代码会清空输入并刷新屏幕。 */
        break;
    case DELETE_KEY:
        if (digits) {
            entered /= 10;
            lcd_write(0, 0xc0 + --digits);
            lcd_write(1, ' ');        /* 用空格覆盖最后一位 */
        }
        return;                      /* 直接返回，保留尚未输入完的内容 */
    case ENTER_KEY:
        if (setting) {
            /* 设置密码时必须恰好输入 4 位，保存后退出设置并重新上锁。 */
            if (digits == 4) {
                password = entered;
                opened = setting = 0;
                unlock_led = 1;
                notice("Reset OK!");
            } else {
                alarm();
                notice("Need 4 digits!");
            }
        } else {
            /* 未输入数字时，确认键无效。 */
            if (!digits) return;
            opened = (digits == 4 && entered == password);
            unlock_led = !opened;
            if (opened) errors = 0;
            else {
                ++errors;
                alarm();
                if (errors == 3) {
                    clear_input();
                    timed_lock();
                    return;
                }
            }
        }
        break;
    }
    clear_input();                   /* 功能键处理完后开始下一次输入 */
    screen();
}

void main(void)
{
    u8 k;
    TMOD = 0x11;             /* 定时器 0、1 均设置为方式 1：16 位定时 */
    ET0 = EA = 1;            /* 允许定时器 0 中断和总中断 */
    unlock_led = 1;
    P2 = 0;
    lcd_rw = lcd_en = 0;     /* LCD 始终写操作，EN 初始为低 */

    /* 按 LCD1602 时序要求完成上电初始化。 */
    delay_ms(40);            /* 等待 LCD 电源稳定 */
    lcd_write(0, 0x38);      /* 8 位数据接口、2 行显示、5×7 点阵 */
    delay_ms(5);
    lcd_write(0, 0x38);
    lcd_write(0, 0x38);
    lcd_write(0, 0x0c);      /* 开显示，关闭光标和闪烁 */
    lcd_write(0, 0x06);      /* 写入后光标右移，画面不移动 */
    screen();

    /* 主循环持续扫描键盘，按键编号同时送到 P2 供仿真观察。 */
    while (1) {
        k = read_key();
        if (k != NO_KEY) {
            P2 = k;
            handle_key(k);
        }
    }
}