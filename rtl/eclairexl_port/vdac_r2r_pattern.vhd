-- Video DAC for board 0.61 and later.
--
-- Each colour channel has six FPGA pins:
--   dac_x(5 downto 1) : 5-bit R-2R ladder (20k arrays), bit 5 is the MSB.
--   dac_x(0)          : single pin through 287k carrying the 3 LSBs as a
--                       DDR pulse pattern (ddr_pattern_gen, the same 3-bit
--                       pattern DAC used by sdm_dac_video on board 0.51).
-- So an 8-bit input is in(7 downto 3) on the ladder plus in(2 downto 0) as a
-- pattern on dac_x(0).
--
-- The pixel value is captured on clk_pixel and re-registered on clk_pattern
-- (the fast video DAC clock from pll_vdac), as sdm_dac_video does. The R-2R
-- bits go through a short delay so they change at about the same time as
-- the pattern output, which has a few clk_pattern cycles of latency
-- (pattern register, DDR input register, DDR output).

library ieee;
use ieee.std_logic_1164.all;
use ieee.numeric_std.all;

entity vdac_r2r_pattern is
    port (
        clk_pixel   : in  std_logic;
        clk_pattern : in  std_logic;
        rst_n       : in  std_logic;
        in_r        : in  std_logic_vector(7 downto 0);
        in_g        : in  std_logic_vector(7 downto 0);
        in_b        : in  std_logic_vector(7 downto 0);
        in_blank_n  : in  std_logic;
        -- Test only, quasi-static (synchronised here). What dac_x(0) does:
        --   "00" normal 3-bit pattern     "01" held low
        --   "10" pattern of 7 - lsbs      "11" held high
        lsb_mode    : in  std_logic_vector(1 downto 0) := "00";
        dac_r       : out std_logic_vector(5 downto 0);
        dac_g       : out std_logic_vector(5 downto 0);
        dac_b       : out std_logic_vector(5 downto 0)
    );
end entity vdac_r2r_pattern;

architecture rtl of vdac_r2r_pattern is
    constant R2R_DELAY : integer := 3;   -- clk_pattern cycles, matches pattern latency

    type t_r2r_pipe is array (0 to R2R_DELAY-1) of std_logic_vector(14 downto 0);

    signal pixel_slow_reg : std_logic_vector(23 downto 0);
    signal pixel_fast_reg : std_logic_vector(23 downto 0);
    signal r2r_pipe       : t_r2r_pipe;
    signal r2r_out        : std_logic_vector(14 downto 0);  -- r(4:0) g(4:0) b(4:0)

    signal mode_sync      : std_logic_vector(3 downto 0) := (others => '0');
    signal mode_reg       : std_logic_vector(1 downto 0) := (others => '0');
    signal force_low      : std_logic;
    signal force_high     : std_logic;
    signal lvl_r          : std_logic_vector(2 downto 0);
    signal lvl_g          : std_logic_vector(2 downto 0);
    signal lvl_b          : std_logic_vector(2 downto 0);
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
    begin
        if rst_n = '0' then
            pixel_fast_reg <= (others => '0');
            r2r_pipe       <= (others => (others => '0'));
        elsif rising_edge(clk_pattern) then
            pixel_fast_reg <= pixel_slow_reg;
            r2r_pipe(0) <= pixel_fast_reg(23 downto 19) &
                           pixel_fast_reg(15 downto 11) &
                           pixel_fast_reg(7 downto 3);
            for i in 1 to R2R_DELAY-1 loop
                r2r_pipe(i) <= r2r_pipe(i-1);
            end loop;
        end if;
    end process;

    process(clk_pattern)
    begin
        if rising_edge(clk_pattern) then
            mode_sync <= mode_sync(1 downto 0) & lsb_mode;
            mode_reg  <= mode_sync(3 downto 2);
        end if;
    end process;
    force_low  <= '1' when mode_reg = "01" else '0';
    force_high <= '1' when mode_reg = "11" else '0';
    lvl_r <= not pixel_fast_reg(18 downto 16) when mode_reg = "10" else pixel_fast_reg(18 downto 16);
    lvl_g <= not pixel_fast_reg(10 downto 8)  when mode_reg = "10" else pixel_fast_reg(10 downto 8);
    lvl_b <= not pixel_fast_reg(2 downto 0)   when mode_reg = "10" else pixel_fast_reg(2 downto 0);

    r2r_out <= r2r_pipe(R2R_DELAY-1);
    dac_r(5 downto 1) <= r2r_out(14 downto 10);
    dac_g(5 downto 1) <= r2r_out(9 downto 5);
    dac_b(5 downto 1) <= r2r_out(4 downto 0);

    pattern_r : entity work.ddr_pattern_gen
        port map (
            clk_pattern => clk_pattern,
            rst_n       => rst_n,
            lvl         => lvl_r,
            force_low   => force_low,
            force_high  => force_high,
            ddr_out     => dac_r(0)
        );

    pattern_g : entity work.ddr_pattern_gen
        port map (
            clk_pattern => clk_pattern,
            rst_n       => rst_n,
            lvl         => lvl_g,
            force_low   => force_low,
            force_high  => force_high,
            ddr_out     => dac_g(0)
        );

    pattern_b : entity work.ddr_pattern_gen
        port map (
            clk_pattern => clk_pattern,
            rst_n       => rst_n,
            lvl         => lvl_b,
            force_low   => force_low,
            force_high  => force_high,
            ddr_out     => dac_b(0)
        );
end architecture rtl;
