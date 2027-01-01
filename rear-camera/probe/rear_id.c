// SPDX-License-Identifier: GPL-2.0-only
/* RC1 one-shot alternate SKU identification. No mode or EEPROM writes. */
#include <linux/module.h>
#include <linux/of.h>
#include <linux/clk.h>
#include <linux/delay.h>
#include <linux/gpio/consumer.h>
#include <linux/regulator/consumer.h>
#include <linux/i2c.h>

static int read_id_byte(struct i2c_client *c, u8 addr, bool wide, u8 reg)
{
	u8 index[] = { 0, reg }, value;
	struct i2c_msg msgs[] = {
		{ .addr = addr, .len = wide ? 2 : 1, .buf = index + !wide },
		{ .addr = addr, .flags = I2C_M_RD, .len = 1, .buf = &value },
	};
	int ret = i2c_transfer(c->adapter, msgs, ARRAY_SIZE(msgs));

	return ret == 2 ? value : ret < 0 ? ret : -EIO;
}

static void identify(struct i2c_client *c, u8 addr, bool wide)
{
	u8 reg = wide ? 0 : 0xf0;
	int hi = read_id_byte(c, addr, wide, reg);
	int lo = hi < 0 ? hi : read_id_byte(c, addr, wide, reg + 1);

	if (lo < 0)
		dev_info(&c->dev, "address %#x ID read error %d\n", addr, lo);
	else
		dev_info(&c->dev, "address %#x ID %#06x\n", addr, hi << 8 | lo);
}

static int alt_probe(struct i2c_client *c)
{
	struct device *dev = &c->dev;
	bool main = c->addr == 0x1a;
	struct regulator *av, *dv, *io;
	struct gpio_desc *reset;
	struct clk *clk;
	int ret;

	if (!of_machine_is_compatible("oppo,cph1911"))
		return -ENODEV;
	clk = devm_clk_get(dev, NULL);
	if (IS_ERR(clk))
		return PTR_ERR(clk);
	reset = devm_gpiod_get(dev, main ? "reset" : "powerdown",
			      main ? GPIOD_OUT_HIGH : GPIOD_OUT_LOW);
	if (IS_ERR(reset))
		return PTR_ERR(reset);
	av = devm_regulator_get_optional(dev, "avdd");
	dv = devm_regulator_get_optional(dev, main ? "dvdd" : "VCAMD");
	io = devm_regulator_get_optional(dev, "iovdd");
	if (IS_ERR(av) || IS_ERR(dv) || IS_ERR(io))
		return dev_err_probe(dev, -ENODEV, "missing supply\n");
	dev_info(dev, "clock %lu AV %d DV %d IO %d\n", clk_get_rate(clk),
		 regulator_get_voltage(av), regulator_get_voltage(dv), regulator_get_voltage(io));
	if (regulator_get_voltage(av) != 2800000 ||
	    regulator_get_voltage(dv) != (main ? 1100000 : 1200000) ||
	    regulator_get_voltage(io) != 1800000 || clk_get_rate(clk) != 24000000)
		return -EINVAL;

	ret = clk_prepare_enable(clk);
	if (ret)
		return ret;
	usleep_range(2000, 3000);
	ret = regulator_enable(main ? av : io);
	if (ret)
		goto off;
	usleep_range(1000, 1500);
	ret = regulator_enable(dv);
	if (ret)
		goto off_first;
	usleep_range(1000, 1500);
	ret = regulator_enable(main ? io : av);
	if (ret)
		goto off_dv;
	usleep_range(5000, 6000);
	gpiod_set_value_cansleep(reset, !main);
	msleep(20);
	if (main) {
		identify(c, 0x2d, true);
		identify(c, 0x10, true);
		identify(c, 0x1a, true);
	} else {
		identify(c, 0x37, false);
		identify(c, 0x3f, false);
	}
	gpiod_set_value_cansleep(reset, main);
	usleep_range(2000, 3000);
	regulator_disable(main ? io : av);
off_dv:
	regulator_disable(dv);
off_first:
	regulator_disable(main ? av : io);
off:
	clk_disable_unprepare(clk);
	return ret;
}

static const struct of_device_id alt_match[] = {
	{ .compatible = "sony,imx398" },
	{ .compatible = "galaxycore,gc2375h" },
	{}
};
static struct i2c_driver alt_driver = {
	.driver = { .name = "rear-id-check", .of_match_table = alt_match },
	.probe = alt_probe,
};
module_i2c_driver(alt_driver);
MODULE_DESCRIPTION("OPPO F11 alternate sensor ID test");
MODULE_LICENSE("GPL");
