-- ---------------------------------------------------------------------------
-- video_test_source : stand-alone test picture for the VGA DAC and HDMI
-- ---------------------------------------------------------------------------
-- Used by tonnere.vhdl when VIDEO_TEST = 1, in place of the Atari video.
-- Everything runs from pll_hdmi: clk_pixel (c0) and clk_hdmi (c1 = 5 x
-- clk_pixel), so the firmware has to program Si5351 PLL1 CLK0 to the pixel
-- clock MODE needs (27 MHz for modes 1 and 5, i.e. any 480p/576p setting).
--
-- Chain: video_timing_core -> test_pattern_generator (4 clock pipeline) ->
--        r/g/b + blank + syncs for the analogue DAC, and
--        3 x TMDS encoder -> 10:1 shifter packed for altddio_out1 (two bits
--        per clk_hdmi, same lane order as scandoubler_hdmi).
--
-- Syncs come out at the wire polarity for MODE (480p/576p: -H -V), for the
-- VGA connector and for the TMDS control bits alike.
-- ---------------------------------------------------------------------------

library ieee;
use ieee.std_logic_1164.all;
use ieee.numeric_std.all;

use work.video_modes_pkg.all;

entity video_test_source is
    generic (
        MODE     : integer := 1;        -- video_modes_pkg: 1 = 720x576p50
        LSB_BAND : boolean := true      -- bottom quarter = DAC bits 2:0 bars
    );
    port (
        clk_pixel : in  std_logic;
        clk_hdmi  : in  std_logic;      -- 5 x clk_pixel, same PLL
        reset_n   : in  std_logic;      -- async, e.g. pll_hdmi locked
        -- shown as three blocks at the top left (bit 2 first): white = 1,
        -- dark grey = 0. Quasi-static, synchronised here.
        marker    : in  std_logic_vector(2 downto 0) := "000";
        -- '1': every active line is the same grey ramp, x/4 across the full
        -- width (4 px per code), no border/marker. For a scope on hsync.
        full_ramp : in  std_logic := '0';
        -- with full_ramp: '1' replaces the ramp with isolated-bit steps,
        -- 90 px each: 0, 128 (MSB only), 0, 120 (ladder bits 6..3 only), 0,
        -- 127, 128 (major carry), 127.
        full_steps : in std_logic := '0';

        -- analogue DAC side (clk_pixel domain)
        r         : out std_logic_vector(7 downto 0);
        g         : out std_logic_vector(7 downto 0);
        b         : out std_logic_vector(7 downto 0);
        blank     : out std_logic;      -- '1' outside the active picture
        hsync     : out std_logic;      -- wire polarity
        vsync     : out std_logic;      -- wire polarity

        -- HDMI side, straight into altddio_out1 (clk_hdmi domain)
        tmds_h    : out std_logic_vector(7 downto 0);
        tmds_l    : out std_logic_vector(7 downto 0)
    );
end entity video_test_source;

architecture rtl of video_test_source is

    constant MODE_DESC : video_mode_t := get_video_mode(MODE);
    constant ACTIVE_W  : integer := MODE_DESC.h_activeLen;
    constant ACTIVE_H  : integer := get_active_height_full(MODE);

    -- Sync polarity on the wire. The timing core makes active-high pulses.
    constant HSYNC_NEG : boolean := (MODE = 1 or MODE = 5 or MODE = 7 or MODE = 10);
    constant VSYNC_NEG : boolean := (MODE = 1 or MODE = 5 or MODE = 7 or MODE = 9);

    -- test_pattern_generator lags the timing core by 4 clocks.
    constant PIPE_LAT  : integer := 4;

    signal rst_shift   : std_logic_vector(15 downto 0) := (others => '1');
    signal rst         : std_logic;

    signal active_s    : std_logic;
    signal active_x_s  : integer;
    signal active_y_s  : integer;
    signal field_odd_s : std_logic;
    signal hs_s        : std_logic;
    signal vs_s        : std_logic;

    signal pipe        : std_logic_vector(3 * PIPE_LAT - 1 downto 0) := (others => '0');
    signal de_d        : std_logic;
    signal hs_d        : std_logic;
    signal vs_d        : std_logic;
    signal hs_wire     : std_logic;
    signal vs_wire     : std_logic;
    signal ctl_b       : std_logic_vector(1 downto 0);

    signal red_s       : std_logic_vector(7 downto 0);
    signal green_s     : std_logic_vector(7 downto 0);
    signal blue_s      : std_logic_vector(7 downto 0);

    -- marker overlay
    signal marker_sync : std_logic_vector(5 downto 0) := (others => '0');
    signal ramp_sync   : std_logic_vector(1 downto 0) := (others => '0');
    signal steps_sync  : std_logic_vector(1 downto 0) := (others => '0');
    signal step_val    : std_logic_vector(7 downto 0);
    signal ramp_val    : std_logic_vector(7 downto 0);
    signal de_prev     : std_logic := '0';
    signal vs_prev     : std_logic := '0';
    signal mx          : integer range 0 to 4095 := 0;
    signal my          : integer range 0 to 4095 := 0;
    signal mk_on       : std_logic;
    signal mk_val      : std_logic_vector(7 downto 0);
    signal red_m       : std_logic_vector(7 downto 0);
    signal green_m     : std_logic_vector(7 downto 0);
    signal blue_m      : std_logic_vector(7 downto 0);

    -- analogue outputs, registered once more
    signal r_reg       : std_logic_vector(7 downto 0) := (others => '0');
    signal g_reg       : std_logic_vector(7 downto 0) := (others => '0');
    signal b_reg       : std_logic_vector(7 downto 0) := (others => '0');
    signal blank_reg   : std_logic := '1';
    signal hs_reg      : std_logic := '0';
    signal vs_reg      : std_logic := '0';

    -- TMDS
    signal enc_r       : std_logic_vector(9 downto 0);
    signal enc_g       : std_logic_vector(9 downto 0);
    signal enc_b       : std_logic_vector(9 downto 0);
    signal enc_r_reg   : std_logic_vector(9 downto 0) := (others => '0');
    signal enc_g_reg   : std_logic_vector(9 downto 0) := (others => '0');
    signal enc_b_reg   : std_logic_vector(9 downto 0) := (others => '0');

    signal mod5        : unsigned(2 downto 0) := (others => '0');
    signal shift_r     : std_logic_vector(9 downto 0) := (others => '0');
    signal shift_g     : std_logic_vector(9 downto 0) := (others => '0');
    signal shift_b     : std_logic_vector(9 downto 0) := (others => '0');
    signal shift_clk   : std_logic_vector(9 downto 0) := (others => '0');

begin

    -- Hold the pipeline in reset for 16 pixel clocks after reset_n rises.
    process (clk_pixel, reset_n)
    begin
        if reset_n = '0' then
            rst_shift <= (others => '1');
        elsif rising_edge(clk_pixel) then
            rst_shift <= rst_shift(14 downto 0) & '0';
        end if;
    end process;
    rst <= rst_shift(15);

    timing_i : entity work.video_timing_core
        generic map ( MODE => MODE )
        port map (
            clk       => clk_pixel,
            reset     => rst,
            hsync     => hs_s,
            vsync     => vs_s,
            active    => active_s,
            active_x  => active_x_s,
            active_y  => active_y_s,
            field_odd => field_odd_s
        );

    pattern_i : entity work.test_pattern_generator
        generic map (
            ACTIVE_W => ACTIVE_W,
            ACTIVE_H => ACTIVE_H,
            LSB_BAND => LSB_BAND
        )
        port map (
            clk       => clk_pixel,
            reset     => rst,
            active    => active_s,
            active_x  => active_x_s,
            active_y  => active_y_s,
            field_odd => field_odd_s,
            r         => red_s,
            g         => green_s,
            b         => blue_s
        );

    -- Delay DE and syncs to line up with the pattern pipeline.
    process (clk_pixel)
    begin
        if rising_edge(clk_pixel) then
            pipe <= pipe(3 * (PIPE_LAT - 1) - 1 downto 0) & vs_s & hs_s & active_s;
        end if;
    end process;
    de_d <= pipe(3 * (PIPE_LAT - 1));
    hs_d <= pipe(3 * (PIPE_LAT - 1) + 1);
    vs_d <= pipe(3 * (PIPE_LAT - 1) + 2);

    ---------------------------------------------------------------------------
    -- Marker: count position from the delayed DE so it lines up with the
    -- pattern pixels. Blocks are 16x16 at x = 16/40/64, y = 16.
    ---------------------------------------------------------------------------
    process (clk_pixel)
    begin
        if rising_edge(clk_pixel) then
            marker_sync <= marker_sync(2 downto 0) & marker;
            ramp_sync   <= ramp_sync(0) & full_ramp;
            steps_sync  <= steps_sync(0) & full_steps;
            de_prev <= de_d;
            vs_prev <= vs_d;
            if de_d = '1' then
                if mx /= 4095 then mx <= mx + 1; end if;
            else
                mx <= 0;
            end if;
            if vs_d = '1' and vs_prev = '0' then
                my <= 0;
            elsif de_d = '0' and de_prev = '1' then
                if my /= 4095 then my <= my + 1; end if;
            end if;
        end if;
    end process;

    process (mx, my, marker_sync)
        variable bi : integer;
    begin
        mk_on <= '0';
        bi := 0;
        if my >= 16 and my < 32 then
            if mx >= 16 and mx < 32 then mk_on <= '1'; bi := 2; end if;
            if mx >= 40 and mx < 56 then mk_on <= '1'; bi := 1; end if;
            if mx >= 64 and mx < 80 then mk_on <= '1'; bi := 0; end if;
        end if;
        if marker_sync(3 + bi) = '1' then
            mk_val <= x"FF";
        else
            mk_val <= x"40";
        end if;
    end process;

    process (mx, de_d, steps_sync)
    begin
        if de_d = '0' then
            ramp_val <= (others => '0');
        elsif steps_sync(1) = '1' then
            if    mx <  90 then ramp_val <= x"00";
            elsif mx < 180 then ramp_val <= x"80";
            elsif mx < 270 then ramp_val <= x"00";
            elsif mx < 360 then ramp_val <= x"78";
            elsif mx < 450 then ramp_val <= x"00";
            elsif mx < 540 then ramp_val <= x"7F";
            elsif mx < 630 then ramp_val <= x"80";
            else                ramp_val <= x"7F";
            end if;
        elsif mx < 1024 then
            ramp_val <= std_logic_vector(to_unsigned(mx / 4, 8));
        else
            ramp_val <= (others => '0');
        end if;
    end process;

    red_m   <= ramp_val when ramp_sync(1) = '1' else
               mk_val   when mk_on = '1'        else red_s;
    green_m <= ramp_val when ramp_sync(1) = '1' else
               mk_val   when mk_on = '1'        else green_s;
    blue_m  <= ramp_val when ramp_sync(1) = '1' else
               mk_val   when mk_on = '1'        else blue_s;

    hs_wire <= not hs_d when HSYNC_NEG else hs_d;
    vs_wire <= not vs_d when VSYNC_NEG else vs_d;
    ctl_b   <= vs_wire & hs_wire;

    ---------------------------------------------------------------------------
    -- Analogue DAC outputs. One register stage so they line up with the TMDS
    -- encoders (which also register once); not that it matters much here.
    ---------------------------------------------------------------------------
    process (clk_pixel)
    begin
        if rising_edge(clk_pixel) then
            r_reg     <= red_m;
            g_reg     <= green_m;
            b_reg     <= blue_m;
            blank_reg <= not de_d;
            hs_reg    <= hs_wire;
            vs_reg    <= vs_wire;
        end if;
    end process;

    r     <= r_reg;
    g     <= g_reg;
    b     <= b_reg;
    blank <= blank_reg;
    hsync <= hs_reg;
    vsync <= vs_reg;

    ---------------------------------------------------------------------------
    -- DVI encode. Syncs ride on the blue lane only (C = vsync & hsync);
    -- red and green send C = "00".
    ---------------------------------------------------------------------------
    encode_b : entity work.encoder
        port map (
            CLK     => clk_pixel,
            DATA    => blue_m,
            C       => ctl_b,
            VDE     => de_d,
            ENCODED => enc_b
        );

    encode_g : entity work.encoder
        port map (
            CLK     => clk_pixel,
            DATA    => green_m,
            C       => "00",
            VDE     => de_d,
            ENCODED => enc_g
        );

    encode_r : entity work.encoder
        port map (
            CLK     => clk_pixel,
            DATA    => red_m,
            C       => "00",
            VDE     => de_d,
            ENCODED => enc_r
        );

    process (clk_pixel)
    begin
        if rising_edge(clk_pixel) then
            enc_r_reg <= enc_r;
            enc_g_reg <= enc_g;
            enc_b_reg <= enc_b;
        end if;
    end process;

    ---------------------------------------------------------------------------
    -- 10:1 serialiser front end: 2 bits per clk_hdmi, LSB first, reload every
    -- 5 clk_hdmi. Same scheme and packing as scandoubler_hdmi, so the
    -- altddio_out1 instance and the HDMI pin mapping stay as they are.
    -- enc_*_reg changes on a clk_pixel edge, which is also a clk_hdmi edge
    -- (same PLL, 5:1), and is stable for the next 5 clk_hdmi cycles.
    ---------------------------------------------------------------------------
    process (clk_hdmi)
    begin
        if rising_edge(clk_hdmi) then
            if mod5(2) = '1' then
                mod5      <= "000";
                shift_r   <= enc_r_reg;
                shift_g   <= enc_g_reg;
                shift_b   <= enc_b_reg;
                shift_clk <= "0000011111";
            else
                mod5      <= mod5 + 1;
                shift_r   <= "00" & shift_r(9 downto 2);
                shift_g   <= "00" & shift_g(9 downto 2);
                shift_b   <= "00" & shift_b(9 downto 2);
                shift_clk <= "00" & shift_clk(9 downto 2);
            end if;
        end if;
    end process;

    tmds_h <= shift_r(0) & not shift_r(0) & shift_g(0) & not shift_g(0) &
              shift_b(0) & not shift_b(0) & shift_clk(0) & not shift_clk(0);
    tmds_l <= shift_r(1) & not shift_r(1) & shift_g(1) & not shift_g(1) &
              shift_b(1) & not shift_b(1) & shift_clk(1) & not shift_clk(1);

end architecture rtl;
