-- Video DAC for board 0.61 and later.
--
-- Each colour channel has six FPGA pins:
--   dac_x(5 downto 1) : 5-bit R-2R ladder (20k arrays), bit 5 is the MSB.
--   dac_x(0)          : single pin through 287k, driven by a first-order
--                       sigma-delta modulator carrying the 3 LSBs.
-- So an 8-bit input is in(7 downto 3) on the ladder plus in(2 downto 0) as a
-- pulse density on dac_x(0) (0/8 .. 7/8).
--
-- The pixel value is captured on clk_pixel and re-registered on clk_pattern
-- (the fast video DAC clock from pll_vdac), the same way sdm_dac_video does.
-- All outputs come straight from clk_pattern registers so the qsf
-- FAST_OUTPUT_REGISTER assignment can pack them into the I/O cells.

library ieee;
use ieee.std_logic_1164.all;
use ieee.numeric_std.all;

entity vdac_r2r_sdm is
    port (
        clk_pixel   : in  std_logic;
        clk_pattern : in  std_logic;
        rst_n       : in  std_logic;
        in_r        : in  std_logic_vector(7 downto 0);
        in_g        : in  std_logic_vector(7 downto 0);
        in_b        : in  std_logic_vector(7 downto 0);
        in_blank_n  : in  std_logic;
        dac_r       : out std_logic_vector(5 downto 0);
        dac_g       : out std_logic_vector(5 downto 0);
        dac_b       : out std_logic_vector(5 downto 0)
    );
end entity vdac_r2r_sdm;

architecture rtl of vdac_r2r_sdm is
    signal pixel_slow_reg : std_logic_vector(23 downto 0);
    signal pixel_fast_reg : std_logic_vector(23 downto 0);

    -- 3-bit accumulators; the carry out is the sigma-delta bit.
    signal acc_r, acc_g, acc_b : unsigned(2 downto 0);
    signal out_r, out_g, out_b : std_logic_vector(5 downto 0);
begin
    process(clk_pixel, rst_n)
    begin
        if rst_n = '0' then
            pixel_slow_reg <= (others => '0');
        elsif rising_edge(clk_pixel) then
            if in_blank_n = '1' then
                pixel_slow_reg <= in_r & in_g & in_b;
            else
                pixel_slow_reg <= (others => '0');
            end if;
        end if;
    end process;

    process(clk_pattern, rst_n)
        variable sum_r, sum_g, sum_b : unsigned(3 downto 0);
    begin
        if rst_n = '0' then
            pixel_fast_reg <= (others => '0');
            acc_r <= (others => '0');
            acc_g <= (others => '0');
            acc_b <= (others => '0');
            out_r <= (others => '0');
            out_g <= (others => '0');
            out_b <= (others => '0');
        elsif rising_edge(clk_pattern) then
            pixel_fast_reg <= pixel_slow_reg;

            sum_r := ('0' & acc_r) + unsigned('0' & pixel_fast_reg(18 downto 16));
            sum_g := ('0' & acc_g) + unsigned('0' & pixel_fast_reg(10 downto 8));
            sum_b := ('0' & acc_b) + unsigned('0' & pixel_fast_reg(2 downto 0));
            acc_r <= sum_r(2 downto 0);
            acc_g <= sum_g(2 downto 0);
            acc_b <= sum_b(2 downto 0);

            out_r <= pixel_fast_reg(23 downto 19) & sum_r(3);
            out_g <= pixel_fast_reg(15 downto 11) & sum_g(3);
            out_b <= pixel_fast_reg(7 downto 3)   & sum_b(3);
        end if;
    end process;

    dac_r <= out_r;
    dac_g <= out_g;
    dac_b <= out_b;
end architecture rtl;
