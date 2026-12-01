#include "stm32f10x.h"                  // Device header
#include "frame.h"

/*
界面： DATA PARA RECD, B4切界面
（一）界面一：DATA
第一行：DATA
第二行：A=x.xxV
第三行：B=x.xxV
第四行：D=x.xxV
其中A为电位器A的电压，B为电位器B的电压，D为两通道电压差的绝对值，即D=|A−B|，例如A=1.32V。电压值均保留两位小数。

（二）界面二：PARA
第一行：PARA
第二行：H=x.xxV
第三行：D=x.xxV
第四行：normal或error
H为高电压报警阈值，D为AB电压差报警阈值（下文称D阈值）。
第四行显示当前报警状态：未报警时显示normal，报警时显示error（LED1或LED2点亮即视为报警）。
H的取值范围为0.5～3.0V，步进值为0.1V；低于0.5V时回绕至3.0V，高于3.0V时回绕至0.5V。
D阈值的取值范围为1.0～1.5V，步进值为0.1V；低于1.0V时回绕至1.5V，高于1.5V时回绕至1.0V。

（三）界面三：RECD
第一行：RECD
第二行：NA=x
第三行：NB=x
第四行：ND=x
NA、NB、ND分别为通道A的报警次数、通道B的报警次数和电压差报警次数，x为十进制数，不限位数。

*/
Frame frame = DATA;




